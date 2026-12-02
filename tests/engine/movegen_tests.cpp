#include "ai/MoveGen.h"
#include "regressions/four_three/cases.h"
#include <algorithm>
#include <iostream>
#include <random>
#include <stdexcept>
void require(bool v,const char* why) { if(!v) throw std::runtime_error(why); }
void check(Evaluator& e,const Board& b) {
    for(int y=0;y<15;++y) for(int x=0;x<15;++x) if(b.at(Point(x,y))==Stone::Empty) {
        Point p(x,y); auto pair=e.evaluateMovePair(b,p);
        require(pair[0]==e.evaluateMoveReference(b,p,Stone::Black),"black move cache stale");
        require(pair[1]==e.evaluateMoveReference(b,p,Stone::White),"white move cache stale");
    }
}
void forcingFourCandidates(Evaluator& evaluator,MoveGenerator& gen) {
    bool addedPlainFour=false;
    for(const auto& fixture:FourThreeFixtures::Cases) {
        Board board;
        for(Point p:fixture.prefix)
            require(board.place(p,board.getCurrentPlayer()),"invalid forcing-four fixture");
        require(board.place(fixture.losing,board.getCurrentPlayer()),"invalid forcing-four fixture reply");
        for(Stone side:{Stone::Black,Stone::White}) {
            const int own=side==Stone::Black?0:1;
            const auto baseline=gen.generateMoves(board,side,12);
            const auto full=gen.generateMoves(board,side,225);
            std::vector<Point> expected;
            for(Point p:full) {
                const auto attack=evaluator.moveThreats(board,p)[own];
                const bool inBaseline=std::find(baseline.begin(),baseline.end(),p)!=baseline.end();
                if(inBaseline || attack.fours>0) expected.push_back(p);
                if(inBaseline || attack.fours==0) continue;
                Board played=board;
                require(played.place(p,side) && played.checkWin()==Stone::Empty,"extra four must be a legal non-winning move");
                bool createsWin=false;
                for(int y=0;y<15 && !createsWin;++y) for(int x=0;x<15 && !createsWin;++x) {
                    if(!played.place(Point(x,y),side)) continue;
                    createsWin=played.checkWin()==side;
                    require(played.undo(),"could not undo four completion");
                }
                require(createsWin,"extra four must create a real winning point");
                if(attack.threes==0) addedPlainFour=true;
            }
            evaluator.resetMoveStats();
            const auto widened=gen.generateMoves(board,side,12,MoveTierMode::Structural,nullptr,nullptr,
                                                 MoveTailPolicy::KeepForcingFours);
            require(widened==expected && evaluator.moveStats().lineScans==0,
                    "forcing-four tail must preserve ranking and reuse cached analysis");
            if(side==board.getCurrentPlayer())
                require(std::find(widened.begin(),widened.end(),fixture.attack)!=widened.end(),
                        "forcing-four tail omitted the certified attack");
        }
    }
    require(addedPlainFour,"forcing-four rule must also exercise a four without a live three");
}
namespace {
constexpr int boardSize=BoardConst::SIZE, boardArea=boardSize*boardSize;
int cellId(Point p) { return p.y*boardSize+p.x; }
Point cell(int id) { return {id%boardSize,id/boardSize}; }

MoveMask winningPoints(Board& board,Stone side) {
    MoveMask wins;
    for(int id=0;id<boardArea;++id) {
        if(!board.place(cell(id),side)) continue;
        if(board.checkWin()==side) wins.set(id);
        require(board.undo(),"could not undo winning-point trial");
    }
    return wins;
}

MoveMask pickedSet(MoveGenerator& gen,const Board& board,Stone side,int width) {
    const Board before=board;
    const auto picked=gen.pickInitiativeMoves(board,side,width);
    require(before.getHash()==board.getHash() && before.getHistory()==board.getHistory() &&
            before.getLastMove()==board.getLastMove() && before.checkWin()==board.checkWin(),
            "initiative picker changed the position");
    MoveMask seen;
    for(int id=0;id<boardArea;++id) {
        const Point p=cell(id);
        require(before.at(p)==board.at(p) && before.nearbyStoneCount(p)==board.nearbyStoneCount(p) &&
                before.isCandidate(p)==board.isCandidate(p),"initiative picker changed the board or its candidate index");
    }
    for(Point p:picked.moves) {
        require(p.isValid() && board.at(p)==Stone::Empty && !seen.test(cellId(p)),
                "initiative picker returned an illegal or duplicate move");
        seen.set(cellId(p));
    }
    return seen;
}

struct ForkOracle { std::vector<Point> threats; MoveMask replies; };
ForkOracle forkReplies(Board board,Stone side,Stone opponent) {
    ForkOracle oracle;
    require(winningPoints(board,side).none() && winningPoints(board,opponent).none(),
            "double-threat fixture already has an immediate five");
    for(int id=0;id<boardArea;++id) {
        const Point p=cell(id);
        if(!board.place(p,opponent)) continue;
        if(winningPoints(board,opponent).count()>=2) oracle.threats.push_back(p);
        require(board.undo(),"could not undo opponent fork trial");
    }
    require(!oracle.threats.empty(),"double-threat fixture has no fork");
    for(int id=0;id<boardArea;++id) {
        if(!board.place(cell(id),side)) continue;
        if(winningPoints(board,side).any()) oracle.replies.set(id);
        else {
            // 多一枚防守子不会凭空制造对方胜点，只需实落复核原先能造双胜点的着法。
            bool blocksAll=true;
            for(Point threat:oracle.threats) {
                if(!board.place(threat,opponent)) continue;
                blocksAll=winningPoints(board,opponent).count()<2;
                require(board.undo(),"could not undo opponent fork after defense");
                if(!blocksAll) break;
            }
            if(blocksAll) oracle.replies.set(id);
        }
        require(board.undo(),"could not undo defense trial");
    }
    return oracle;
}

void initiativeCandidates(MoveGenerator& gen) {
    for(Stone side:{Stone::Black,Stone::White}) {
        const Stone opp=side==Stone::Black?Stone::White:Stone::Black;
        const auto p=[side](int x,int y) { return side==Stone::Black?Point(x,y):Point(y,x); };
        const auto put=[](Board& b,Point q,Stone who) {
            require(b.place(q,who) && b.checkWin()==Stone::Empty,"invalid initiative fixture");
        };
        Board now;
        for(int x=2;x<=5;++x) put(now,p(x,7),opp);
        auto wins=winningPoints(now,opp);
        require(wins.count()==2 && pickedSet(gen,now,side,1)==wins,"width dropped a forced blocking point");
        put(now,p(1,7),side);
        wins=winningPoints(now,opp);
        require(wins.count()==1 && pickedSet(gen,now,side,1)==wins,"single forced block admitted another move");
        for(int x=8;x<=11;++x) put(now,p(x,3),side);
        wins=winningPoints(now,side);
        require(wins.count()==2 && pickedSet(gen,now,side,1)==wins,"own immediate wins must precede all blocks");

        Board forks;
        for(int x=5;x<=7;++x) put(forks,p(x,7),opp);
        for(int x=0;x<3;++x) put(forks,p(x,1),side);
        const auto single=forkReplies(forks,side,opp);
        require(single.replies.test(cellId(p(4,7))) && single.replies.test(cellId(p(3,1))) &&
                pickedSet(gen,forks,side,1)==single.replies,"open-four replies must include direct and remote defenses");
        for(int x=5;x<=7;++x) put(forks,p(x,12),opp);
        const auto both=forkReplies(forks,side,opp);
        require(!both.replies.test(cellId(p(4,7))) && both.replies.test(cellId(p(3,1))) &&
                pickedSet(gen,forks,side,1)==both.replies,"a defense of only one of two threats survived");

        Board crossed;
        for(int x=4;x<=6;++x) { put(crossed,p(x,7),opp); put(crossed,p(7,x),opp); }
        put(crossed,p(3,7),side); put(crossed,p(7,3),side);
        const auto split=forkReplies(crossed,side,opp);
        require(split.threats==std::vector<Point>{p(7,7)} && split.replies.count()==3 &&
                pickedSet(gen,crossed,side,1)==split.replies,"two blocked fours on different lines were not defended");

        Board unprotected;
        for(int y:{7,12}) for(int x=5;x<=7;++x) put(unprotected,p(x,y),opp);
        require(forkReplies(unprotected,side,opp).replies.none() && pickedSet(gen,unprotected,side,2).any(),
                "no common defense or counter-four must fall back to ordinary legal moves");

        Board quiet;
        const auto cross=[&](int x,int y,Stone who) {
            for(Point step:{Point(-1,0),Point(1,0),Point(0,-1),Point(0,1)})
                put(quiet,p(x+step.x,y+step.y),who);
        };
        cross(3,3,opp); cross(11,3,opp); cross(7,11,side);
        const Point attack=p(7,11);
        const auto mixed=gen.generateMoves(quiet,side,2);
        require(std::find(mixed.begin(),mixed.end(),attack)==mixed.end(),
                "quiet fixture no longer distinguishes the mixed candidate order");
        const auto balanced=pickedSet(gen,quiet,side,2);
        require(balanced.count()==2 && balanced.test(cellId(attack)) &&
                (balanced.test(cellId(p(3,3))) || balanced.test(cellId(p(11,3)))),
                "two ordinary slots must offer both sides' best attacking opportunities");
    }
}
}
void stagedOpenFour(MoveGenerator& gen) {
    for(Stone side:{Stone::Black,Stone::White}) {
        const Stone opponent=side==Stone::Black?Stone::White:Stone::Black;
        const bool transposed=side==Stone::White;
        const auto point=[transposed](int x,int y) { return transposed?Point(y,x):Point(x,y); };
        const auto id=[](Point p) { return p.y*15+p.x; };
        const Point counter=point(3,1), jump=point(4,1);
        Board board;
        for(int x=0;x<3;++x) require(board.place(point(x,1),side),"counter-four fixture");
        MoveMask priority;
        auto candidates=[&] { return gen.generateMoves(board,side,1,MoveTierMode::Structural,nullptr,nullptr,
                                                        MoveTailPolicy::DefendOpenFour,&priority); };
        require(candidates()==gen.generateMoves(board,side,1) && priority.none(),
                "own four alone must not trigger the defense stage");
        for(int x=5;x<=7;++x) require(board.place(point(x,7),opponent),"open-four threat fixture");
        for(bool secondLine:{false,true}) {
            if(secondLine)
                for(int x=5;x<=7;++x) require(board.place(point(x,12),opponent),"second open-four threat fixture");
            const auto baseline=gen.generateMoves(board,side,1);
            require(std::find(baseline.begin(),baseline.end(),counter)==baseline.end(),
                    "baseline must omit the remote counter-four");
            const auto staged=candidates();
            MoveMask expected;
            expected.set(id(counter));
            expected.set(id(jump));
            if(!secondLine) { expected.set(id(point(4,7))); expected.set(id(point(8,7))); }
            require(priority==expected,"incorrect open-four defense set");
            MoveMask appeared;
            bool reachedOrdinary=false;
            for(Point move:staged) {
                require(!appeared.test(id(move)),"duplicate staged move");
                appeared.set(id(move));
                if(!priority.test(id(move))) {
                    reachedOrdinary=true;
                    require(std::find(baseline.begin(),baseline.end(),move)!=baseline.end(),
                            "stage added an ordinary move");
                    continue;
                }
                require(!reachedOrdinary,"a defense came after an ordinary move");
                Board defended=board;
                require(defended.place(move,side),"illegal staged move");
                if(move==counter || move==jump) {
                    require(winningPoints(defended,side).count()==1,"counter-four must really threaten five");
                } else {
                    for(int y=0;y<15;++y) for(int x=0;x<15;++x) {
                        if(!defended.place({x,y},opponent)) continue;
                        require(winningPoints(defended,opponent).count()<=1,"block left an opponent open-four reply");
                        require(defended.undo(),"could not undo threat trial");
                    }
                }
            }
            require((appeared&expected)==expected,"stage omitted a required defense or counter-four");
        }
        require(board.place(point(8,7),opponent) && board.place(point(9,7),side),"immediate win fixture");
        const auto urgent=candidates();
        require(priority.none() && !urgent.empty() && urgent.front()==point(4,7),
                "open-four defense stage must not displace a mandatory five block");
    }
}
void stagedFourThree(Evaluator& evaluator,MoveGenerator& gen) {
    for(Stone side:{Stone::Black,Stone::White}) {
        const Stone opponent=side==Stone::Black ? Stone::White : Stone::Black;
        Board board;
        for(int x=0;x<3;++x) require(board.place({x,1},side),"counter-four fixture");
        MoveMask priority;
        const auto staged=[&] {
            return gen.generateMoves(board,side,1,MoveTierMode::Structural,nullptr,nullptr,
                                     MoveTailPolicy::RapfiDefense,&priority);
        };
        require(staged()==gen.generateMoves(board,side,1) && priority.none(),
                "Rapfi defense stage changed a position without enemy pressure");
        for(Point p:{Point(4,7),Point(5,7),Point(6,7),Point(7,6),Point(7,8)})
            require(board.place(p,opponent),"opponent four-three fixture");
        require(board.place({3,7},side),"close one end of the opponent four");
        const Point launch(7,7),fourEnd(8,7),threeEnd(7,5),counter(3,1);
        const auto threat=evaluator.moveThreats(board,launch)[opponent==Stone::Black ? 0 : 1];
        require(threat.fours==1 && threat.openFours==0 && threat.threes==1,"expected a blocked-four/live-three");
        const auto original=board.getHash();
        const auto history=board.getHistory();
        const auto moves=staged();
        for(Point p:{launch,fourEnd,threeEnd,counter}) {
            require(priority.test(cellId(p)) && std::count(moves.begin(),moves.end(),p)==1,
                    "Rapfi stage dropped a direct defense or counter-four at width one");
        }
        require(!priority.test(cellId({14,14})) && original==board.getHash() && history==board.getHistory(),
                "Rapfi stage marked an unrelated point or modified the board");
        require(board.place(launch,opponent),"turn the threat into a mandatory block");
        const auto urgent=staged();
        require(priority.none() && !urgent.empty() && urgent.front()==fourEnd,
                "Rapfi stage must not displace the immediate five block");
    }
}
int main() {
    Evaluator e; MoveGenerator gen(e); std::mt19937 rng(22);
    for(int game=0;game<12;++game) {
        Board b; e.beginPosition(b); check(e,b);
        for(int k=0;k<35 && b.checkWin()==Stone::Empty;++k) {
            Point p(rng()%15,rng()%15);
            if(b.place(p,b.getCurrentPlayer())) { e.makeMove(b,p); check(e,b); }
        }
        while(b.undo()) { e.unmakeMove(); check(e,b); }
    }
    Board b; b.place(Point(7,7),Stone::Black); b.place(Point(8,7),Stone::White);
    e.beginPosition(b); e.resetMoveStats();
    auto first=gen.generateMoves(b,Stone::Black);
    auto cold=e.moveStats(); e.resetMoveStats();
    auto second=gen.generateMoves(b,Stone::Black); auto warm=e.moveStats();
    require(first==second && warm.lineScans==0 && warm.cacheHits>0,"repeated move generation rescanned lines");
    std::cout<<"Cold direction reads="<<cold.lineScans<<" repeated reads="<<warm.lineScans<<" reused="<<warm.cacheHits<<'\n';
    Board threats;
    for(Point p:{Point(6,7),Point(8,7),Point(7,6),Point(7,8),Point(9,1),Point(10,1),Point(11,1)})
        require(threats.place(p,Stone::Black),"threat tier fixture");
    require(threats.place(Point(8,1),Stone::White),"blocked four fixture");
    const Point cross(7,7), four(12,1);
    const auto doubleThree=e.moveThreats(threats,cross)[0];
    const auto blockedFour=e.moveThreats(threats,four)[0];
    require(doubleThree.threes==2 && !doubleThree.forcing(),"expected a double-three without a four");
    require(blockedFour.fours==1 && blockedFour.openFours==0 && !blockedFour.five,"expected a blocked four");
    require(e.evaluateMove(threats,cross,Stone::Black)>e.evaluateMove(threats,four,Stone::Black),
            "fixture must expose the score/shape mismatch");
    for(Stone side:{Stone::Black,Stone::White}) {
        const auto capped=gen.generateMoves(threats,side,1);
        require(!capped.empty() && capped.front()==four,"a real four must outrank the higher-scoring double-three");
        for(Point p:capped) require(p!=cross,"double-three must not bypass the candidate cap");
    }

    const auto legacy=gen.generateMoves(threats,Stone::White,225,MoveTierMode::LegacyScore);
    require(!legacy.empty() && legacy.front()==cross,"leaf ordering must still prioritize the legacy score tier");
    forcingFourCandidates(e,gen);
    stagedOpenFour(gen);
    stagedFourThree(e,gen);
    initiativeCandidates(gen);

    Board sameLine;
    for(int x:{3,5,7,9}) require(sameLine.place(Point(x,7),Stone::Black),"same-line double-four fixture");
    const Point split(6,7);
    const auto splitThreat=e.moveThreats(sameLine,split)[0];
    require(!splitThreat.five && splitThreat.fours>0,"two same-line winning points must qualify for the four tier");
    require(sameLine.place(split,Stone::Black) && sameLine.checkWin()==Stone::Empty,"split must not already win");
    for(int x:{4,8}) {
        require(sameLine.place(Point(x,7),Stone::Black) && sameLine.checkWin()==Stone::Black,
                "both same-line completions must win");
        require(sameLine.undo(),"restore same-line fixture");
    }
    std::cout<<"Move generation cache regressions passed\n";
}
