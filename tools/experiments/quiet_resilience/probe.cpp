#include "ai/Evaluator.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr int Side=BoardConst::SIZE, Cells=Side*Side;
struct Peak { Point point; int score=0; };
struct Assessment {
    int baseline=0, value=0;
    bool quiet=false;
    std::array<int,2> floors{};
    std::array<Peak,2> peaks{};
};

void check(bool ok,const char* why) {
    if(!ok) throw std::runtime_error(why);
}
bool touches(Point a,Point b) {
    const int x=std::abs(a.x-b.x), y=std::abs(a.y-b.y);
    return std::max(x,y)<=4 && (x==0 || y==0 || x==y);
}

int pressureFloor(Board& board,Evaluator& eval,Stone attacker,Peak peak,
                  const std::vector<Point>& empty,bool exhaustive) {
    int floor=peak.score;
    const auto defender=attacker==Stone::Black ? Stone::White : Stone::Black;
    for(Point block:empty) {
        // 不碰当前最佳落点的四条九格线，就不可能把最佳值压到原值以下。
        if(!exhaustive && (!floor || !touches(block,peak.point))) continue;
        check(board.place(block,defender),"illegal defensive placement");
        int response=0;
        for(Point attack:empty) {
            if(attack==block) continue;
            response=std::max(response,eval.evaluateMove(board,attack,attacker));
            if(!exhaustive && response>=floor) break;
        }
        check(board.undo(),"failed to undo defensive placement");
        floor=std::min(floor,response);
    }
    return floor;
}

Assessment assess(Board board,Evaluator& eval,bool exhaustive=false) {
    Assessment result;
    result.value=result.baseline=eval.evaluateFull(board,Stone::Black);
    std::vector<Point> empty;
    for(int id=0;id<Cells;++id) {
        Point p(id%Side,id/Side);
        if(board.at(p)!=Stone::Empty) continue;
        const auto& a=eval.analyzeMove(board,p);
        if(a[0].five || a[1].five || a[0].fours || a[1].fours) return result;
        empty.push_back(p);
        for(int c:{0,1}) if(a[c].score>result.peaks[c].score) result.peaks[c]={p,a[c].score};
    }
    result.quiet=true;
    for(int c:{0,1})
        result.floors[c]=pressureFloor(board,eval,c==0 ? Stone::Black : Stone::White,result.peaks[c],empty,exhaustive);
    result.value+=result.floors[0]-result.floors[1];
    return result;
}

void selfTest() {
    Evaluator eval;
    Board board, swapped;
    const auto cross=[&](int x,int y) {
        for(Point d:{Point(1,0),Point(-1,0),Point(0,1),Point(0,-1)}) {
            const Point p(x+d.x,y+d.y);
            check(board.place(p,Stone::Black) && swapped.place({Side-1-p.y,p.x},Stone::White),"invalid cross");
        }
    };
    cross(3,3);
    const auto single=assess(board,eval);
    check(single.quiet && single.floors[0]<single.peaks[0].score,"one cross must be disruptable");
    check(single.floors==assess(board,eval,true).floors,"restricted blockers differ from whole-board trials");
    cross(11,11);
    const auto paired=assess(board,eval), mirror=assess(swapped,eval);
    check(paired.quiet && paired.floors[0]==paired.peaks[0].score && paired.floors[0]>single.floors[0],
          "one stone should not disrupt both separated crosses");
    check(paired.floors==assess(board,eval,true).floors,"two-cross whole-board trials disagree");
    check(mirror.quiet && mirror.value==-paired.value && paired.floors[0]==mirror.floors[1],
          "resilience changed under rotation and color exchange");
    Board mixed;
    for(Point p:{Point(5,7),Point(9,8),Point(7,7),Point(9,10),Point(6,5),Point(11,9)})
        check(mixed.place(p,mixed.getCurrentPlayer()),"invalid mixed-color fixture");
    const auto both=assess(mixed,eval);
    check(both.quiet && both.floors[0]>0 && both.floors[1]>0 && both.floors==assess(mixed,eval,true).floors,
          "mixed-color pressure differs from whole-board trials");
    Board tactical;
    for(int x=5;x<=7;++x) check(tactical.place({x,7},Stone::Black),"invalid tactical fixture");
    const auto fallback=assess(tactical,eval);
    check(!fallback.quiet && fallback.value==fallback.baseline,"forcing position must keep its ordinary evaluation");
    std::cout<<"quiet resilience self-test passed\n";
}
}

int main(int argc,char** argv) {
    try {
        if(argc==2 && std::string(argv[1])=="--selftest") { selfTest(); return 0; }
        if(argc!=1) return 2;
        Evaluator eval;
        for(std::string row;std::getline(std::cin,row);) {
            std::istringstream input(row);
            int count=0;
            check(static_cast<bool>(input>>count) && count>=0 && count<Cells,"invalid history length");
            Board board;
            for(int i=0;i<count;++i) {
                int id=0;
                check(static_cast<bool>(input>>id) && id>=0 && id<Cells,"invalid point");
                check(board.place({id%Side,id/Side},board.getCurrentPlayer()) && board.checkWin()==Stone::Empty,
                      "illegal or terminal sample");
            }
            std::string extra;
            check(!(input>>extra),"unexpected sample field");
            const auto a=assess(board,eval);
            std::cout<<a.baseline<<' '<<a.value<<' '<<a.quiet<<'\n';
        }
        return std::cin.bad() ? 3 : 0;
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
