#include "AIEngine.h"
#include "VCFWinningPoints.h"
#include <algorithm>
#include <chrono>

namespace {
constexpr int Side=BoardConst::SIZE;
constexpr int Cells=Side*Side;

int firstPoint(const std::bitset<Cells>& mask) {
    for(int i=0;i<Cells;++i)
        if(mask.test(i)) return i;
    return -1;
}
}

AIEngine::AIEngine()
    : moveGen_(evaluator_), searcher_(evaluator_, moveGen_), vcfSearcher_(evaluator_), threatSearcher_(evaluator_) {}

SearchResult AIEngine::think(const Board& board,int timeLimitMs,const std::atomic<bool>* cancel,SearchOptions options) {
#ifdef GOMOKU_ROOT_TRACE
    // 成五、必挡、VCF 和取消可能根本不进主搜索，不能留下前一手的窗口。
    if(options.rootTrace) options.rootTrace->reset();
#endif
    const auto start=std::chrono::steady_clock::now();
    const auto total=std::chrono::milliseconds(std::max(1,timeLimitMs));
    const auto deadline=start+total;
    auto cancelled=[] { SearchResult r; r.status=SearchStatus::Cancelled; return r; };
    if(cancel && cancel->load()) return cancelled();
    const auto& history=board.getHistory();
    if(board.checkWin()!=Stone::Empty || history.size()==Cells) {
        SearchResult r; r.status=SearchStatus::Terminal; return r;
    }
    if(history.empty()) return {Point(7,7),0,1,1,SearchReason::Opening,SearchStatus::Move};
    const Stone current=board.getCurrentPlayer();
    const Stone opponent=current==Stone::Black?Stone::White:Stone::Black;
    const vcf_detail::WinningPoints points(board);
    const int ownWin=firstPoint(points.find(current));
    if(cancel && cancel->load()) return cancelled();
    if(ownWin>=0) {
        // 保留原按行试落时访问的空点数，与既有统计口径一致。
        long long tacticalNodes=ownWin+1;
        for(Point p:history)
            if(p.y*Side+p.x<ownWin) --tacticalNodes;
        return {Point(ownWin%Side,ownWin/Side),SearchScore::Mate-1,1,tacticalNodes,
                SearchReason::ImmediateWin,SearchStatus::Move};
    }
    const auto opponentWins=points.find(opponent);
    if(cancel && cancel->load()) return cancelled();
    const auto threatCount=opponentWins.count();
    const long long tacticalNodes=2*(Cells-static_cast<long long>(history.size()));
    if(threatCount==1) {
        const int blockId=firstPoint(opponentWins);
        const Point block(blockId%Side,blockId/Side);
        Board probe=board;
        probe.place(block,current);
        int defendedScore=evaluator_.evaluateFull(probe,current);
        if(cancel && cancel->load()) return cancelled();
        return {block,defendedScore,1,tacticalNodes,SearchReason::ForcedDefense,SearchStatus::Move};
    }
    if(options.hybridTactics && options.vcf) {
        const auto tactics=threatSearcher_.run(board,current,options.vcfMaxAttackMoves,
                      options.vcfWorkUnits,start+total/4,cancel);
        if(cancel && cancel->load()) return cancelled();
        if(tactics.win.isValid()) {
            // 和旧 VCF 一样上报进攻手数；杀分仍按棋局半手距离编码。
            SearchResult result{tactics.win,SearchScore::Mate-tactics.matePlies,(tactics.matePlies+1)/2,
                                tacticalNodes+tactics.nodes,SearchReason::ThreatProof,SearchStatus::Move};
            result.threatNodes=tactics.nodes;
            result.threatWork=tactics.work;
            return result;
        }
        const RootSearchPlan plan{deadline,tactics.defenses};
        auto result=searcher_.search(board,current,timeLimitMs,cancel,options,&plan);
        result.nodes+=tacticalNodes+tactics.nodes;
        result.threatNodes=tactics.nodes;
        result.threatWork=tactics.work;
        result.threatRestricted=tactics.defenses.any();
        if(threatCount>1 && result.status==SearchStatus::Move) {
            result.score=-SearchScore::Mate+2;
            result.reason=SearchReason::MultipleThreatLoss;
        }
        return result;
    }
    ThreatResult extra;
    long long threatMicros=0;
    if((options.proveAttack || options.filterDefense) && options.threatMs>0) {
        const auto stageStart=std::chrono::steady_clock::now();
        const auto stop=std::min(start+total/4,stageStart+std::chrono::milliseconds(options.threatMs));
        extra=threatSearcher_.run(board,current,6,options.vcfWorkUnits,stop,cancel,options.proveAttack,options.filterDefense);
        const auto finish=std::chrono::steady_clock::now();
        threatMicros=std::chrono::duration_cast<std::chrono::microseconds>(finish-stageStart).count();
        if(cancel && cancel->load()) return cancelled();
        // 防守集合先独立验完；进攻证明耗尽剩余预算不能推翻已有的防守结论。
        if(finish>=stop) { extra.win={}; extra.matePlies=0; }
        if(extra.win.isValid()) {
            SearchResult r{extra.win,SearchScore::Mate-extra.matePlies,0,tacticalNodes+extra.nodes,
                           SearchReason::ThreatProof,SearchStatus::Move};
            r.provenPlies=extra.matePlies; r.threatNodes=extra.nodes; r.threatWork=extra.work;
            r.threatMicros=threatMicros;
            return r;
        }
    }
    VCFResult vcf;
    bool vcfRan=false;
    long long vcfMicros=0;
    const auto recordVCF=[&](SearchResult& result) {
        if(!vcfRan) return;
        result.vcfRan=true;
        result.vcfAborted=vcf.status==VCFStatus::Aborted;
        result.vcfNodes=vcf.nodes;
        result.vcfWorkUnits=vcf.workUnits;
        result.vcfAttacksTried=vcf.attacksTried;
        result.vcfMicros=vcfMicros;
    };
    const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
    if(options.vcf && remaining>0) {
        VCFOptions vcfOptions;
        vcfOptions.maxAttackMoves=options.vcfMaxAttackMoves;
        vcfOptions.maxWorkUnits=options.vcfWorkUnits;
        vcfOptions.timeBudgetMs=std::min(options.vcfTimeBudgetMs,static_cast<int>(remaining));
        vcfOptions.rankAttacks=options.rankVCFAttacks;
        const auto vcfStart=std::chrono::steady_clock::now();
        vcf=vcfSearcher_.find(board,current,vcfOptions,cancel);
        vcfMicros=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-vcfStart).count();
        vcfRan=true;
        if(vcf.status==VCFStatus::Proven && vcf.move.isValid()) {
            SearchResult result{vcf.move,SearchScore::Mate-vcf.attackMoves,vcf.attackMoves,
                                tacticalNodes+vcf.nodes,SearchReason::VCFProof,SearchStatus::Move};
            recordVCF(result);
            result.nodes+=extra.nodes; result.threatNodes=extra.nodes; result.threatWork=extra.work;
            result.threatMicros=threatMicros;
            return result;
        }
        if(cancel && cancel->load()) return cancelled();
    }
    const RootSearchPlan plan{deadline,extra.defenses};
    SearchResult result=searcher_.search(board,current,timeLimitMs,cancel,options,&plan);
    recordVCF(result);
    result.nodes+=tacticalNodes+extra.nodes;
    result.threatNodes=extra.nodes; result.threatWork=extra.work; result.threatMicros=threatMicros;
    result.threatRestricted=extra.defenses.any();
    if(threatCount>1 && result.status==SearchStatus::Move) {
        result.score=-SearchScore::Mate+2; result.reason=SearchReason::MultipleThreatLoss;
    }
    return result;
}
