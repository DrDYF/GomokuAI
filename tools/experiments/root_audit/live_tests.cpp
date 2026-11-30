#include "ai/AIEngine.h"
#include "ai/RootTrace.h"
#include <algorithm>
#include <atomic>
#include <bitset>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
constexpr int Limit=10000, Depth=3, Inf=SearchScore::Infinity, Side=BoardConst::SIZE;

void require(bool ok,const char* why) {
    if(!ok) throw std::runtime_error(why);
}
void play(Board& board,Point p) {
    require(board.place(p,board.getCurrentPlayer()),"illegal fixture move");
}
void requireEmpty(const RootTrace& trace) {
    require(trace.last.depth==0 && trace.last.order.empty() && trace.last.visits.empty() &&
            trace.pending.depth==0 && trace.pending.order.empty() && trace.pending.visits.empty(),
            "previous root evidence leaked into a non-search result");
}
void seedBothLayers(RootTrace& trace) {
    const std::vector<Point> order{{7,7}};
    trace.reset();
    trace.begin(1,order);
    trace.enter(order[0],-Inf,Inf,false);
    trace.returned(0);
    trace.commit();
    trace.begin(2,order);
    trace.enter(order[0],-Inf,Inf,false);
    require(trace.last.depth==1 && trace.pending.depth==2 && !trace.pending.visits.back().value &&
            std::string_view(trace.pending.visits.back().bound())=="unfinished",
            "partial layer replaced the committed layer or acquired a search score");
}
void windowEdges() {
    RootTrace t;
    seedBothLayers(t);
    t.reset();
    requireEmpty(t);
    const std::vector<Point> order{{0,0},{1,1},{2,2},{3,3}};
    t.begin(3,order);
    t.enter(order[0],-5,9,false); t.returned(-5);
    t.enter(order[1],-5,9,false); t.returned(9);
    t.enter(order[2],-5,9,true); t.scouted(-7,false); t.returned(-7);
    t.enter(order[3],-5,9,true); t.scouted(0,true);
    require(!t.pending.visits.back().value && t.pending.visits.back().narrow==0 &&
            std::string_view(t.pending.visits.back().bound())=="unfinished",
            "a scout score was promoted to the unfinished re-search result");
    t.returned(4);
    t.commit();
    const auto& v=t.last.visits;
    require(t.last.order==order && v.size()==4 &&
            std::string_view(v[0].bound())=="upper" && std::string_view(v[1].bound())=="lower" &&
            std::string_view(v[2].bound())=="upper" && std::string_view(v[3].bound())=="exact" &&
            v[2].narrow==-7 && !v[2].researched && v[3].narrow==0 && v[3].researched && v[3].value==4,
            "root window edges, scout bounds, or final re-search value were misclassified");
}

auto membership(const Board& b,const std::vector<Point>& moves) {
    std::bitset<Side*Side> keys;
    for(Point p:moves) {
        require(p.isValid() && b.at(p)==Stone::Empty,"illegal root candidate");
        const int id=p.y*Side+p.x;
        require(!keys.test(id),"duplicate root candidate");
        keys.set(id);
    }
    return keys;
}
void verifyLast(const Board& b,const RootTrace& trace,const SearchResult& got,bool& sawUpper) {
    Evaluator eval;
    MoveGenerator gen(eval);
    const auto candidates=gen.generateMoves(b,b.getCurrentPlayer(),SearchOptions{}.rootCandidates);
    const auto& layer=trace.last;
    require(got.status==SearchStatus::Move && got.reason==SearchReason::Normal && got.depth==Depth &&
            layer.depth==Depth && layer.visits.size()==layer.order.size() && layer.order.size()>1 &&
            membership(b,candidates)==membership(b,layer.order),"completed layer does not contain the root candidates");
    int alpha=-Inf;
    Point best;
    for(std::size_t i=0;i<layer.visits.size();++i) {
        const auto& v=layer.visits[i];
        require(v.move==layer.order[i] && v.alpha==alpha && v.beta==Inf && v.value &&
                v.scout==(i!=0) && bool(v.narrow)==v.scout,"visit order, root window, or scout flags mismatch");
        const int score=*v.value;
        if(v.scout) {
            require(v.researched==(*v.narrow>alpha && *v.narrow<v.beta),
                    "re-search decision does not match the actual null-window score");
            if(!v.researched) require(score==*v.narrow,"a rejected scout changed its returned value");
        } else require(!v.researched,"the first full-window child was marked as a re-search");
        if(score>alpha) {
            require(std::string_view(v.bound())=="exact","a root improvement lacks a full-window result");
            alpha=score; best=v.move;
        } else {
            require(std::string_view(v.bound())=="upper","fail-low at root was reported as exact");
            sawUpper|=v.scout && !v.researched;
        }
    }
    require(best==got.move && alpha==got.score,"trace no longer explains first-best tie breaking or root score");
}
void parity(const SearchResult& a,const SearchResult& b) {
    require(a.move==b.move && a.score==b.score && a.depth==b.depth && a.status==b.status &&
            a.reason==b.reason && a.nodes==b.nodes && a.quiescenceNodes==b.quiescenceNodes &&
            a.vcfNodes==b.vcfNodes && a.vcfWorkUnits==b.vcfWorkUnits,
            "enabling root tracing changed deterministic fixed-depth output or work");
}

void sameGame() {
    Board board;
    play(board,{7,7}); play(board,{4,4});
    AIEngine plain,traced,opponent;
    RootTrace trace;
    SearchOptions opts;
    opts.maxDepth=Depth;
    opts.vcf=false;
    auto observed=opts;
    observed.rootTrace=&trace;
    bool sawUpper=false;
    for(int turn=0;turn<2;++turn) {
        require(board.getCurrentPlayer()==Stone::Black,"consecutive requests must belong to the same side");
        const auto before=board.getHistory();
        const auto a=plain.think(board,Limit,nullptr,opts);
        const auto b=traced.think(board,Limit,nullptr,observed);
        parity(a,b);
        verifyLast(board,trace,b,sawUpper);
        require(board.getHistory()==before,"root tracing modified the source board");
        if(turn==0) {
            // 两个黑方实例都跨手保留置换表；白方用独立实例，以实际回复推进同一盘棋。
            play(board,b.move);
            const auto white=opponent.think(board,Limit,nullptr,opts);
            require(white.status==SearchStatus::Move && white.move.isValid(),"opponent supplied no move");
            play(board,white.move);
        }
    }
    require(sawUpper,"live fixture never exercised a root fail-low scout");

    Board win;
    for(Point p:{Point(0,0),Point(14,14),Point(1,0),Point(12,13),
                Point(2,0),Point(9,11),Point(3,0),Point(14,8)}) play(win,p);
    const auto instant=traced.think(win,Limit,nullptr,observed);
    require(instant.status==SearchStatus::Move && instant.reason==SearchReason::ImmediateWin &&
            instant.move==Point(4,0),"immediate-win fixture did not take the fast path");
    requireEmpty(trace);
    seedBothLayers(trace);
    Board empty;
    const auto opening=traced.think(empty,Limit,nullptr,observed);
    require(opening.status==SearchStatus::Move && opening.reason==SearchReason::Opening,"opening was not handled");
    requireEmpty(trace);
    seedBothLayers(trace);
    std::atomic<bool> stop{true};
    const auto cancelled=traced.think(board,Limit,&stop,observed);
    require(cancelled.status==SearchStatus::Cancelled && !cancelled.move.isValid(),"pre-cancel was not respected");
    requireEmpty(trace);
}
}

int main() {
    try {
        windowEdges();
        sameGame();
        std::cout<<"root trace parity, bounds and bypass regressions passed\n";
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
    return 0;
}
