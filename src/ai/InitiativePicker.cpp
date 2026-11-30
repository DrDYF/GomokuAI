#include "MoveGen.h"
#include <algorithm>
#include <cstdlib>

namespace {
constexpr int Side=BoardConst::SIZE, Cells=Side*Side;
enum class Threat { Quiet, Three, DoubleThree, Four, FourThree, Fork };

Threat grade(const LandingAnalysis& a) {
    if(a.openFours || a.fours>1) return Threat::Fork;
    if(a.fours) return a.threes ? Threat::FourThree : Threat::Four;
    if(a.threes>1) return Threat::DoubleThree;
    return a.threes ? Threat::Three : Threat::Quiet;
}

struct Bid {
    std::array<Threat,2> grade;
    std::array<int,2> score;
    int distance;
};

Point point(int id) { return {id%Side,id/Side}; }
}

InitiativeSelection MoveGenerator::pickInitiativeMoves(const Board& board,Stone color,int width) {
    InitiativeSelection result;
    if(width<=0 || color==Stone::Empty || board.checkWin()!=Stone::Empty) return result;
    const int own=color==Stone::Black ? 0 : 1, other=1-own;
    std::array<Bid,Cells> bids;
    std::array<std::uint8_t,Cells> ids;
    int count=0;
    MoveMask wins[2], counters;
    std::vector<Point> possibleForks;
    evaluator_.forEachCandidateAnalysis(board,[&](Point p,const MoveAnalysis& a) {
        const int id=p.y*Side+p.x;
        ids[count++]=static_cast<std::uint8_t>(id);
        auto& b=bids[id];
        b={{grade(a[0]),grade(a[1])},{a[0].score,a[1].score},
           std::abs(p.x-Side/2)+std::abs(p.y-Side/2)};
        if(a[own].five) wins[own].set(id);
        if(a[other].five) wins[other].set(id);
        if(a[own].fours) counters.set(id);
        if(b.grade[other]==Threat::Fork) possibleForks.push_back(p);
    });
    if(!count) return result;
    if(wins[own].any() || wins[other].any()) {
        const bool canWin=wins[own].any();
        result.phase=canWin ? InitiativePhase::WinNow : InitiativePhase::BlockFive;
        const auto& required=wins[canWin ? own : other];
        for(int i=0;i<count;++i) if(required.test(ids[i])) result.moves.push_back(point(ids[i]));
        return result;
    }

    const auto better=[&](int a,int b,int side) {
        const auto& x=bids[a];
        const auto& y=bids[b];
        if(x.grade[side]!=y.grade[side]) return x.grade[side]>y.grade[side];
        if(x.score[side]!=y.score[side]) return x.score[side]>y.score[side];
        if(x.score[1-side]!=y.score[1-side]) return x.score[1-side]>y.score[1-side];
        if(x.distance!=y.distance) return x.distance<y.distance;
        return a<b;
    };
    MoveMask direct;
    if(forkBlocks(board,own==0 ? Stone::White : Stone::Black,possibleForks,direct)) {
        // 只有能占住全部双胜威胁，或能迫使对手先应手的棋才可能守住。
        const auto eligible=direct|counters;
        if(eligible.any()) {
            auto end=std::partition(ids.begin(),ids.begin()+count,[&](int id) { return eligible.test(id); });
            const auto group=[&](int id) {
                return bids[id].grade[own]==Threat::Fork ? 0 : direct.test(id) ? 1 : 2;
            };
            std::sort(ids.begin(),end,[&](int a,int b) {
                return group(a)!=group(b) ? group(a)<group(b) : better(a,b,own);
            });
            result.phase=InitiativePhase::AnswerFork;
            for(auto it=ids.begin();it!=end;++it) result.moves.push_back(point(*it));
            return result;
        }
        // 没有直接应手时不从候选器返回杀分，让主搜索继续选择抵抗。
    }

    const int k=std::min(width,count);
    std::array<std::uint8_t,Cells> opponents;
    std::copy_n(ids.begin(),count,opponents.begin());
    for(int side:{own,other}) {
        auto& lane=side==own ? ids : opponents;
        std::partial_sort(lane.begin(),lane.begin()+k,lane.begin()+count,
                          [&](int a,int b) { return better(a,b,side); });
    }
    // 两份名单都从完整候选池提名；重复的点不多占名额。每份取前 k 已足以填满并集。
    int turn=bids[opponents[0]].grade[other]>bids[ids[0]].grade[own] ? other : own;
    int cursor[2]={};
    MoveMask picked;
    result.moves.reserve(k);
    while(static_cast<int>(result.moves.size())<k) {
        const auto& lane=turn==own ? ids : opponents;
        auto& i=cursor[turn];
        while(picked.test(lane[i])) ++i;
        const int id=lane[i++];
        picked.set(id);
        result.moves.push_back(point(id));
        turn=1-turn;
    }
    return result;
}
