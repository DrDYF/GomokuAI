#include "MoveGen.h"
#include "VCFWinningPoints.h"
#include <algorithm>
#include <cstdlib>

namespace {
int pointId(Point p) { return p.y*BoardConst::SIZE+p.x; }
}

bool MoveGenerator::forkBlocks(const Board& board,Stone opponent,const std::vector<Point>& threats,MoveMask& blocks) {
    if(threats.empty()) return false;
    vcf_detail::WinningPoints wins(board);
    bool found=false;
    for(Point threat:threats) {
        wins.update(threat,opponent,true);
        auto ends=wins.find(opponent);
        wins.update(threat,opponent,false);
        const auto count=ends.count();
        if(count<2) continue;
        // 先占威胁点，或去掉恰有两个胜点中的一个；同时有多处威胁时必须都化解。
        if(count>2) ends.reset();
        ends.set(pointId(threat));
        if(found) blocks&=ends;
        else { blocks=ends; found=true; }
        if(blocks.none()) break;
    }
    return found;
}

bool MoveGenerator::fourThreeBlocks(const Board& board,Stone opponent,const std::vector<Point>& threats,MoveMask& blocks) {
    const int side=opponent==Stone::Black ? 0 : 1;
    bool found=false;
    for(Point threat:threats) {
        MoveMask replies;
        replies.set(pointId(threat));
        const auto& analysis=evaluator_.readGeneratedAnalysis(board,threat)[side];
        const auto& shapes=evaluator_.moveShapes_[pointId(threat)];
        // 除了抢发起点，还要保留破坏冲四或唯一活三的点；挡掉多条活三中的一条不够。
        for(int d=0;d<4;++d) {
            const auto shape=shapes[d][side];
            if(shape!=ShapeType::BLOCKED_FOUR && !(shape==ShapeType::THREE && analysis.threes==1)) continue;
            int8_t line[9];
            board.readLandingLine(threat,d,line);
            line[4]=static_cast<int8_t>(opponent);
            const auto& direction=Board::LandingDirections[d];
            for(int i=0;i<9;++i) if(line[i]==0) {
                line[i]=static_cast<int8_t>(side==0 ? Stone::White : Stone::Black);
                if(evaluator_.pattern_.recognizeLine(line,line[4])!=shape)
                    replies.set(pointId({threat.x+(i-4)*direction[0],threat.y+(i-4)*direction[1]}));
                line[i]=0;
            }
        }
        blocks=found ? blocks&replies : replies;
        found=true;
        if(blocks.none()) break;
    }
    return found;
}

MoveGenerator::MoveGenerator(Evaluator& evaluator):evaluator_(evaluator) {}

std::vector<Point> MoveGenerator::generateMoves(const Board& board,Stone color,int maxCount,MoveTierMode mode,
                                               std::array<std::array<int,2>,225>* scores,Point* omittedFourThree,
                                               MoveTailPolicy tailPolicy,MoveMask* priority) {
    if(omittedFourThree) *omittedFourThree=Point{};
    if(priority) priority->reset();
    if(maxCount<=0 || board.checkWin()!=Stone::Empty) return {};
    std::vector<ScoredMove> scored;
    scored.reserve(std::min(225,maxCount)+16);
    const int own=color==Stone::Black?0:1;
    const bool rapfi=mode==MoveTierMode::Structural && tailPolicy==MoveTailPolicy::RapfiDefense;
    const bool defend=rapfi || (mode==MoveTierMode::Structural && tailPolicy==MoveTailPolicy::DefendOpenFour);
    bool immediate=false;
    std::vector<Point> openFourThreats;
    std::vector<Point> fourThreeThreats;
    const auto scoreMove=[&](Point p,const MoveAnalysis& analysis) {
        if(scores) (*scores)[p.y*15+p.x]={analysis[0].score,analysis[1].score};
        const int attack=analysis[own].score, defense=analysis[1-own].score;
        int tier;
        bool retainFork=false;
        if(mode==MoveTierMode::LegacyScore) {
            tier=attack>=ShapeScore::FIVE ? 0 : defense>=ShapeScore::FIVE ? 1 :
                 defense>=ShapeScore::BLOCKED_FOUR ? 2 : attack>=ShapeScore::BLOCKED_FOUR ? 3 : 4;
        } else {
            tier=analysis[own].five ? 0 : analysis[1-own].five ? 1 :
                 analysis[1-own].fours>0 ? 2 : analysis[own].fours>0 ? 3 : 4;
            // 同方向有两个胜点，或不同方向各有一个胜点。
            retainFork=analysis[own].openFours>0 || analysis[own].fours>1;
            if(defend) {
                immediate|=tier<=1;
                const auto& enemy=analysis[1-own];
                if(enemy.openFours>0 || (rapfi && enemy.fours>1)) openFourThreats.push_back(p);
                else if(rapfi && enemy.fours==1 && enemy.threes>0) fourThreeThreats.push_back(p);
            }
        }
        int score=attack+defense*11/10;
        score=score*4+28-(std::abs(p.x-7)+std::abs(p.y-7));
        scored.push_back({p,score,tier,retainFork});
    };
    evaluator_.forEachCandidateAnalysis(board,scoreMove);
    const auto less=[](const ScoredMove& a,const ScoredMove& b) {
        if(a<b) return true;
        if(b<a) return false;
        return a.move.y*15+a.move.x<b.move.y*15+b.move.x;
    };
    const auto k=std::min<std::size_t>(maxCount,scored.size());
    std::partial_sort(scored.begin(),scored.begin()+k,scored.end(),less);
    MoveMask defenseStage;
    const Stone opponent=color==Stone::Black ? Stone::White : Stone::Black;
    if(defend && !immediate && (forkBlocks(board,opponent,openFourThreats,defenseStage) ||
                                 (rapfi && fourThreeBlocks(board,opponent,fourThreeThreats,defenseStage)))) {
        // 冲四可以在别处先手反击，但能否救局仍由搜索判定。
        for(const auto& candidate:scored) {
            const auto& attack=evaluator_.readGeneratedAnalysis(board,candidate.move)[own];
            if(attack.fours>0) defenseStage.set(pointId(candidate.move));
        }
        if(rapfi) {
            // 专门防点不受普通候选的邻域限制，也不挤占已选的普通名额。
            for(int id=0;id<BoardConst::SIZE*BoardConst::SIZE;++id) if(defenseStage.test(id)) {
                const Point p{id%BoardConst::SIZE,id/BoardConst::SIZE};
                if(!board.isCandidate(p)) scoreMove(p,evaluator_.analyzeMove(board,p));
            }
        }
        if(priority) *priority=defenseStage;
    }
    auto middle=scored.begin()+k;
    const bool staged=defenseStage.any();
    // 冲四迫使对手应手，不能和普通着一起按固定名额丢掉。
    const int retainedTier=mode==MoveTierMode::Structural && tailPolicy==MoveTailPolicy::KeepForcingFours ? 3 : 2;
    auto end=std::partition(middle,scored.end(),[&](const ScoredMove& m) {
        return m.tier<=retainedTier || m.retainFork || (staged && defenseStage.test(pointId(m.move)));
    });
    std::sort(middle,end,less);
    if(omittedFourThree && mode==MoveTierMode::Structural) {
        // 只查看被截掉的冲四，沿用已计算的棋形和排名，不重造候选或排序。
        auto best=scored.end();
        for(auto it=end;it!=scored.end();++it) {
            if(it->tier!=3 || (best!=scored.end() && !less(*it,*best))) continue;
            const auto& attack=evaluator_.readGeneratedAnalysis(board,it->move)[own];
            if(attack.threes>0) best=it;
        }
        if(best!=scored.end()) *omittedFourThree=best->move;
    }
    std::vector<Point> result;
    result.reserve(end-scored.begin());
    if(staged) {
        for(auto it=scored.begin();it!=end;++it)
            if(defenseStage.test(pointId(it->move))) result.push_back(it->move);
    }
    for(auto it=scored.begin();it!=end;++it)
        if(!staged || !defenseStage.test(pointId(it->move))) result.push_back(it->move);
    return result;
}
