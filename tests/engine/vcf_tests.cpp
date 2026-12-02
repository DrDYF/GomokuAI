#include "ai/AIEngine.h"
#include "ai/VCFSearch.h"
#include "ai/VCFWinningPoints.h"
#include <atomic>
#include <iostream>
#include <random>
#include <stdexcept>

void require(bool value,const char* reason) { if(!value) throw std::runtime_error(reason); }
void place(Board& board,Point point,Stone color) {
    require(board.place(point,color),"fixture setup failed");
}
std::vector<Point> bruteWins(Board& board,Stone color) {
    std::vector<Point> winning;
    for(int y=0;y<BoardConst::SIZE;++y) for(int x=0;x<BoardConst::SIZE;++x) {
        Point p(x,y);
        if(!board.place(p,color)) continue;
        if(board.checkWin()==color) winning.push_back(p);
        board.undo();
    }
    return winning;
}

void checkWinningMasks() {
    const Point start[]={{0,14},{14,0},{0,0},{0,14}};
    for(int d=0;d<4;++d) for(Stone side:{Stone::Black,Stone::White}) {
        Board board;
        const Point origin=start[d];
        const int dx=Board::LandingDirections[d][0],dy=Board::LandingDirections[d][1];
        const auto point=[&](int k) { return Point(origin.x+k*dx,origin.y+k*dy); };
        for(int i:{0,1,3,4,5}) place(board,point(i),side);
        vcf_detail::WinningPoints points(board);
        const auto before=points.find(side);
        require(before.count()==1 && before.test(point(2).y*BoardConst::SIZE+point(2).x),
                "only the gap forming an overline can win");
        const Stone other=side==Stone::Black?Stone::White:Stone::Black;
        place(board,point(2),other);
        points.update(point(2),other,true);
        require(points.find(side).none(),"opponent stone must mask the winning point");
        require(board.undo(),"fixture undo failed");
        points.update(point(2),other,false);
        require(points.find(side)==before,"undo must restore the winning point");
    }
}

void checkProof(const Board& board,const VCFResult& result,Stone attacker) {
    require(result.status==VCFStatus::Proven && result.move.isValid(),"expected VCF proof");
    require(!result.attackLine.empty() && result.attackLine.front()==result.move,"proof line missing root move");
    Board after=board;
    const Stone defender=attacker==Stone::Black?Stone::White:Stone::Black;
    for(Point attack:result.attackLine) {
        require(after.place(attack,attacker),"proof line attack must be legal");
        if(after.checkWin()==attacker) return;
        require(bruteWins(after,defender).empty(),"opponent can win immediately");
        const auto winning=bruteWins(after,attacker);
        require(!winning.empty(),"every nonterminal proof attack must create a winning point");
        if(winning.size()>=2) return;
        require(after.place(winning.front(),defender),"forced defense must be legal");
        require(after.checkWin()!=defender,"defender cannot win while blocking a proof line");
    }
    throw std::runtime_error("proof line ended without a win or terminal fork");
}

void checkRankedAttacks() {
    for(Stone attacker:{Stone::Black,Stone::White}) {
        const Stone defense=attacker==Stone::Black ? Stone::White : Stone::Black;
        Board board;
        for(int i=8;i<=10;++i) {
            place(board,{i,11},attacker);
            place(board,{11,i},attacker);
        }
        place(board,{7,11},defense);
        place(board,{11,7},defense);
        const auto hash=board.getHash();
        require(bruteWins(board,attacker).empty(),"fixture already has a five");
        const auto launches=vcf_detail::WinningPoints(board).fourLaunches(attacker);
        for(int id=0;id<BoardConst::SIZE*BoardConst::SIZE;++id) {
            const Point p{id%BoardConst::SIZE,id/BoardConst::SIZE};
            if(!board.place(p,attacker)) {
                require(!launches.test(id),"generated an occupied attack");
                continue;
            }
            require(launches.test(id)==!bruteWins(board,attacker).empty(),
                    "attack mask differs from independent placement");
            require(board.undo(),"attack oracle failed to restore the board");
        }
        Evaluator evaluator;
        VCFSearcher search(evaluator);
        VCFOptions old; old.timeBudgetMs=2000;
        VCFOptions ranked=old; ranked.rankAttacks=true;
        const auto plain=search.find(board,attacker,old);
        const auto ordered=search.find(board,attacker,ranked);
        checkProof(board,plain,attacker);
        checkProof(board,ordered,attacker);
        require(ordered.move==Point(11,11) && ordered.attacksTried==1 && ordered.workUnits<plain.workUnits,
                "ordered attacks wasted trials before a double winning point");

        VCFOptions tiny=ranked; tiny.maxWorkUnits=1;
        const auto bounded=search.find(board,attacker,tiny);
        std::atomic<bool> cancel{true};
        const auto cancelled=search.find(board,attacker,ranked,&cancel);
        require(bounded.status==VCFStatus::Aborted && bounded.workUnits==1 && !bounded.move.isValid() &&
                bounded.attackLine.empty() && cancelled.status==VCFStatus::Aborted && !cancelled.move.isValid(),
                "budget or cancellation published a partial proof");
        require(board.getHash()==hash,"ranked proof search changed the source board");

        Board singleFour;
        for(int x=4;x<=6;++x) place(singleFour,{x,7},attacker);
        place(singleFour,{3,7},defense);
        require(search.find(singleFour,attacker,ranked).status==VCFStatus::NotProven,
                "a blockable four must not prove a win after ranking");
        for(int x=4;x<=7;++x) place(board,{x,2},defense);
        require(search.find(board,attacker,ranked).status==VCFStatus::NotProven,
                "ranking treated an immediate opponent counter-win as a proof");
    }
}

bool winsInTwoAttacks(Board& board,Stone attacker) {
    const Stone defender=attacker==Stone::Black?Stone::White:Stone::Black;
    if(!bruteWins(board,attacker).empty()) return true;
    std::vector<Point> moves;
    board.appendCandidates(moves);
    for(Point p:moves) {
        if(!board.place(p,attacker)) continue;
        const bool fork=bruteWins(board,defender).empty() && bruteWins(board,attacker).size()>=2;
        board.undo();
        if(fork) return true;
    }
    return false;
}

void checkHybrid() {
    using Clock=ThreatSearch::Clock;
    for(Stone attack:{Stone::Black,Stone::White}) {
        const Stone defense=attack==Stone::Black?Stone::White:Stone::Black;
        Board cross;
        for(Point p:{Point(6,7),Point(8,7),Point(7,6),Point(7,8)}) place(cross,p,attack);
        for(Point p:{Point(0,0),Point(2,0),Point(4,1),Point(0,3)}) place(cross,p,defense);
        if(attack==Stone::White) place(cross,{14,14},defense);
        Evaluator eval;
        ThreatSearch tactical(eval);
        const auto run=[&](const Board& b,int turns=3,int units=30000) {
            return tactical.run(b,attack,turns,units,Clock::now()+std::chrono::seconds(2),nullptr);
        };
        const auto won=run(cross);
        require(won.win==Point(7,7) && won.matePlies==5,"double-three proof must include every defense");
        require(!run(cross,2).win.isValid(),"double-three proof exceeded attack depth");
        require(!run(cross,3,1).win.isValid(),"work exhaustion must not produce a proof");
        require(!tactical.run(cross,attack,3,30000,Clock::now(),nullptr).win.isValid(),
                "expired tactical phase produced a proof");
        Board child=cross;
        place(child,won.win,attack);
        int checked=0;
        for(int i=0;i<225;++i) {
            const Point p(i%15,i/15);
            if(!child.place(p,defense)) continue;
            require(child.checkWin()==Stone::Empty && winsInTwoAttacks(child,attack),
                    "independent enumeration refuted double-three proof");
            child.undo();
            ++checked;
        }
        require(checked==225-static_cast<int>(child.getHistory().size()),"incomplete defense enumeration");
        SearchOptions opts;
        opts.hybridTactics=true;
        const auto decision=AIEngine{}.think(cross,1500,nullptr,opts);
        require(decision.reason==SearchReason::ThreatProof && decision.move==won.win && decision.threatNodes>0 &&
                decision.depth==3 && decision.score==SearchScore::Mate-5,
                "hybrid engine did not dispatch the proven attack");
    }

    Board defense;
    for(Point p:{Point(6,7),Point(7,7),Point(8,7)}) place(defense,p,Stone::White);
    for(Point p:{Point(3,1),Point(4,1),Point(5,1)}) place(defense,p,Stone::Black);
    Evaluator eval;
    ThreatSearch tactical(eval);
    const auto allowed=tactical.run(defense,Stone::Black,0,30000,Clock::now()+std::chrono::seconds(2),nullptr).defenses;
    require(allowed.any() && allowed.test(2+15) && !allowed.test(0),"root plan dropped a counter-four or kept a pass");
    MoveGenerator gen(eval);
    Searcher search(eval,gen);
    RootSearchPlan plan{Clock::now(),MoveMask{}.set(224)};
    const auto expired=search.search(defense,Stone::Black,1500,nullptr,{},&plan);
    require(expired.status==SearchStatus::Move && expired.move==Point(14,14) && expired.depth==0,
            "shared expired deadline must retain a legal allowed move outside ordinary candidates");
}

int main() {
    checkWinningMasks();
    checkRankedAttacks();
    checkHybrid();
    Board fork;
    for(int x=4;x<=6;++x) place(fork,Point(x,7),Stone::Black);
    for(int y=4;y<=6;++y) place(fork,Point(7,y),Stone::Black);
    place(fork,Point(3,7),Stone::White);
    place(fork,Point(7,3),Stone::White);
    Evaluator eval; VCFSearcher vcf(eval);
    const uint64_t originalHash=fork.getHash();
    const size_t originalMoves=fork.getHistory().size();
    VCFOptions options; options.maxAttackMoves=4; options.maxWorkUnits=30000; options.timeBudgetMs=500;
    VCFResult proven=vcf.find(fork,Stone::Black,options);
    checkProof(fork,proven,Stone::Black);
    require(fork.getHash()==originalHash && fork.getHistory().size()==originalMoves,"proof search modified source board");
    std::cout<<"Fork proof move="<<proven.move.x<<','<<proven.move.y<<" work="<<proven.workUnits<<"\n";

    Board blockable;
    for(int x=4;x<=6;++x) place(blockable,Point(x,7),Stone::Black);
    place(blockable,Point(3,7),Stone::White);
    VCFResult shallow=vcf.find(blockable,Stone::Black,options);
    require(shallow.status==VCFStatus::NotProven,"a single blockable four must not be reported as proof");

    Board exhausted;
    place(exhausted,Point(7,7),Stone::Black);
    place(exhausted,Point(8,8),Stone::White);
    VCFResult blocked=vcf.find(exhausted,Stone::Black,options);
    require(blocked.status==VCFStatus::NotProven,"a quiet position must not prove VCF");

    Board counterWin;
    for(int x=4;x<=6;++x) place(counterWin,Point(x,7),Stone::Black);
    for(int y=4;y<=6;++y) place(counterWin,Point(7,y),Stone::Black);
    for(int x=4;x<=7;++x) place(counterWin,Point(x,10),Stone::White);
    VCFResult counter=vcf.find(counterWin,Stone::Black,options);
    require(counter.status==VCFStatus::NotProven,"defender's immediate counter-win must refute attack");

    std::atomic<bool> cancelled{true};
    VCFResult cancel=vcf.find(fork,Stone::Black,options,&cancelled);
    require(cancel.status==VCFStatus::Aborted && !cancel.move.isValid(),"cancel must never report an unproved move");
    VCFOptions tiny=options; tiny.maxWorkUnits=1;
    VCFResult bounded=vcf.find(fork,Stone::Black,tiny);
    require(bounded.status==VCFStatus::Aborted && !bounded.move.isValid() && bounded.workUnits<=1,
            "work-budget exhaustion must safely abort");

    SearchOptions aiOptions; aiOptions.vcf=true; aiOptions.vcfTimeBudgetMs=250;
    AIEngine engine;
    SearchResult integrated=engine.think(fork,1200,nullptr,aiOptions);
    require(integrated.status==SearchStatus::Move && integrated.reason==SearchReason::VCFProof,
            "AIEngine must use opt-in proven VCF result");
    require(integrated.move==proven.move && integrated.vcfNodes>0 && integrated.vcfWorkUnits>0,
            "integrated VCF result/diagnostics mismatch");
    AIEngine baseline;
    SearchOptions disabled=aiOptions; disabled.vcf=false;
    SearchResult ordinary=baseline.think(fork,700,nullptr,disabled);
    require(ordinary.status==SearchStatus::Move && ordinary.move.isValid() && ordinary.reason!=SearchReason::VCFProof,
            "disabled VCF must retain legal standard-search fallback");

    std::mt19937 rng(0x5eed);
    for(int game=0;game<24;++game) {
        Board random;
        for(int ply=0;ply<18 && random.checkWin()==Stone::Empty;++ply) {
            Point p(static_cast<int>(rng()%15),static_cast<int>(rng()%15));
            if(random.place(p,random.getCurrentPlayer()) && random.checkWin()!=Stone::Empty) break;
        }
        VCFResult randomResult=vcf.find(random,random.getCurrentPlayer(),options);
        if(randomResult.status==VCFStatus::Proven) checkProof(random,randomResult,random.getCurrentPlayer());
    }
    std::cout<<"VCF proof, counter-threat, cancellation, budget and integration regressions passed\n";
}
