#include "ai/Search.h"
#include "ai/VCFWinningPoints.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Clock=std::chrono::steady_clock;
constexpr int Side=BoardConst::SIZE, Cells=Side*Side, MaxMs=10000;

void require(bool valid,const char* why) { if(!valid) throw std::runtime_error(why); }
int indexOf(Point p) { return p.y*Side+p.x; }
Point point(int id) { return {id%Side,id/Side}; }
Stone other(Stone side) { return side==Stone::Black ? Stone::White : Stone::Black; }
long long micros(Clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-since).count();
}
int integer(std::istream& in,int low,int high,const char* why) {
    int value=0;
    require(static_cast<bool>(in>>value) && value>=low && value<=high,why);
    return value;
}

struct Request { std::string kind; int depth=0,move=-1; Board board; };
Request parse(const std::string& line) {
    std::istringstream in(line);
    Request q;
    in>>q.kind;
    require(q.kind=="pool" || q.kind=="branch" || q.kind=="root","unknown command");
    if(q.kind!="pool") q.depth=integer(in,1,60,"invalid depth");
    if(q.kind=="branch") q.move=integer(in,0,Cells-1,"invalid branch point");
    const int n=integer(in,0,Cells-1,"invalid history length");
    for(int i=0;i<n;++i) {
        const int id=integer(in,0,Cells-1,"invalid history point");
        require(q.board.place(point(id),q.board.getCurrentPlayer()) && q.board.checkWin()==Stone::Empty,
                "illegal or terminal history");
    }
    std::string extra;
    require(!(in>>extra),"trailing input");
    require(q.move<0 || q.board.at(point(q.move))==Stone::Empty,"occupied branch point");
    return q;
}

bool quiet(const Board& b) {
    vcf_detail::WinningPoints wins(b);
    for(Stone side:{Stone::Black,Stone::White}) if(wins.find(side).any()) return false;
    // 已知原盘没有胜点；逐个空格假落后出现的胜点一定是这一手新造出的。
    for(int i=0;i<Cells;++i) {
        const auto p=point(i);
        if(b.at(p)!=Stone::Empty) continue;
        for(Stone side:{Stone::Black,Stone::White}) {
            wins.update(p,side,true);
            const bool four=wins.find(side).any();
            wins.update(p,side,false);
            if(four) return false;
        }
    }
    return true;
}
const char* phaseName(InitiativePhase phase) {
    switch(phase) {
    case InitiativePhase::Ordinary: return "ordinary";
    case InitiativePhase::WinNow: return "win_now";
    case InitiativePhase::BlockFive: return "block_five";
    case InitiativePhase::AnswerFork: return "answer_fork";
    }
    throw std::runtime_error("unknown initiative phase");
}
void points(std::ostream& out,const std::vector<Point>& v) {
    out<<'[';
    for(std::size_t i=0;i<v.size();++i) { if(i) out<<','; out<<indexOf(v[i]); }
    out<<']';
}
void pools(std::ostream& out,const Board& b) {
    Evaluator eval;
    MoveGenerator gen(eval);
    const auto side=b.getCurrentPlayer();
    const auto width=SearchOptions{}.rootCandidates;
    const auto stock=gen.generateMoves(b,side,width);
    const auto selected=gen.pickInitiativeMoves(b,side,width);
    const auto geometry=gen.generateMoves(b,side,Cells);
    out<<"{\"kind\":\"pool\",\"side\":"<<int(side)<<",\"phase\":\""<<phaseName(selected.phase)
       <<"\",\"quiet\":"<<(quiet(b)?"true":"false")<<",\"stock\":";
    points(out,stock);
    out<<",\"initiative\":"; points(out,selected.moves);
    out<<",\"geometry\":"; points(out,geometry); out<<'}';
}

struct Trial {
    const char* status="timeout";
    bool complete=false;
    int depth=0;
    std::optional<int> move,score,lastMove,lastScore,staticScore;
    long long nodes=0,wallUs=0;
};
std::string optional(std::optional<int> n) { return n ? std::to_string(*n) : "null"; }
void write(std::ostream& out,const Request& q,const Trial& r) {
    out<<"{\"kind\":\""<<q.kind<<"\",\"target_depth\":"<<q.depth<<",\"depth\":"<<r.depth
       <<",\"side\":"<<int(q.board.getCurrentPlayer())<<",\"complete\":"<<(r.complete?"true":"false")
       <<",\"status\":\""<<r.status<<"\",\"move\":"<<optional(r.move)<<",\"score\":"<<optional(r.score)
       <<",\"nodes\":"<<r.nodes<<",\"wall_us\":"<<r.wallUs;
    if(q.kind=="root") out<<",\"last_move\":"<<optional(r.lastMove)<<",\"last_score\":"<<optional(r.lastScore);
    if(q.kind=="branch") out<<",\"static_score\":"<<optional(r.staticScore);
    out<<'}';
}
}

struct SearchRegression {
    Evaluator eval;
    MoveGenerator gen{eval};
    Searcher search{eval,gen};

    void cold(int depth) {
        eval=Evaluator{};
        search.options_=SearchOptions{};
        search.options_.maxDepth=depth;
        search.tt_.clear();
        search.ttQuiescenceDepth_=search.options_.quiescenceDepth;
        search.killers_={}; search.history_={}; search.stats_={};
        search.timeUp_=false; search.cancel_=nullptr; search.nodes_=0;
    }
    Trial branch(const Board& root,int id,int depth,int budget) {
        const auto start=Clock::now(), end=start+std::chrono::milliseconds(budget);
        cold(depth);
        search.deadline_=end;
        Board b=root;
        eval.beginPosition(b);
        const Stone side=b.getCurrentPlayer();
        require(b.place(point(id),side),"illegal forced move");
        eval.makeMove(b,point(id));
        Trial r;
        r.staticScore=eval.evaluate(b,side);
        // 深度含根着，保留 ply=1 的候选策略、将杀距离以及根方评分视角。
        const int value=-search.negamax(b,other(side),depth-1,-SearchScore::Infinity,SearchScore::Infinity,1);
        r.complete=!search.timeUp_ && Clock::now()<end;
        require(b.undo(),"failed to undo forced move");
        eval.unmakeMove();
        require(b.getHash()==root.getHash() && b.getHistory()==root.getHistory(),"branch did not restore board");
        r.move=id;
        if(r.complete) { r.status="complete"; r.depth=depth; r.score=value; }
        r.nodes=search.nodes_+search.stats_.quiescenceNodes;
        r.wallUs=micros(start);
        return r;
    }
    Trial root(const Board& b,int depth,int budget) {
        const auto start=Clock::now(), end=start+std::chrono::milliseconds(budget);
        cold(depth);
        Trial r;
        const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(end-Clock::now()).count();
        if(left>0) {
            const auto got=search.search(b,b.getCurrentPlayer(),static_cast<int>(left),nullptr,search.options_);
            require(got.status==SearchStatus::Move && got.move.isValid() && b.at(got.move)==Stone::Empty,
                    "root returned an illegal move");
            r.nodes=got.nodes; r.depth=got.depth;
            if(got.depth>0) { r.lastMove=indexOf(got.move); r.lastScore=got.score; }
            r.complete=got.depth==depth && !search.timeUp_ && Clock::now()<end;
            if(r.complete) {
                r.status="complete"; r.move=r.lastMove; r.score=r.lastScore;
            } else if(got.depth<depth && !search.timeUp_ && got.depth>0 && got.score>=SearchScore::Mate-3) {
                r.status="short_mate";
            }
        }
        r.wallUs=micros(start);
        return r;
    }
};

namespace {
void selftest(SearchRegression& probe) {
    for(const auto& text:{"pool 2 112 128","pool 3 112 128 111"}) {
        const auto b=parse(text).board;
        require(quiet(b),"quiet fixture creates a forcing move");
        Evaluator eval;
        MoveGenerator gen(eval);
        const auto list=gen.generateMoves(b,b.getCurrentPlayer(),SearchOptions{}.rootCandidates);
        for(int depth:{1,2}) {
            const auto normal=probe.root(b,depth,MaxMs);
            require(normal.complete && normal.move && normal.score,"fixed-depth root did not finish");
            int best=-SearchScore::Infinity;
            std::optional<int> chosen;
            for(Point p:list) {
                const auto result=probe.branch(b,indexOf(p),depth,MaxMs);
                require(result.complete && result.score,"fixed-depth branch did not finish");
                Board child=b;
                require(child.place(p,b.getCurrentPlayer()) &&
                        result.staticScore==eval.evaluateFull(child,b.getCurrentPlayer()),
                        "static score differs from full evaluation for the root side");
                best=std::max(best,*result.score);
                if(indexOf(p)==*normal.move) chosen=result.score;
            }
            require(best==*normal.score && chosen==normal.score,"cold branch maximum disagrees with root");
        }
        const auto cut=probe.branch(b,indexOf(list.front()),2,0), cutRoot=probe.root(b,2,0);
        require(!cut.complete && !cut.score && cut.staticScore && !cutRoot.complete && !cutRoot.score,
                "timeout leaked a search score or discarded the separate static score");
    }
    for(const auto& text:{"pool 8 0 157 1 189 2 104 3 161","pool 9 29 0 59 1 149 2 160 3 155"}) {
        const auto b=parse(text).board;
        const auto forced=probe.branch(b,4,2,MaxMs), normal=probe.root(b,1,MaxMs), early=probe.root(b,2,MaxMs);
        require(!quiet(b) && forced.score==SearchScore::Mate-1 && normal.score==forced.score && normal.move==4,
                "immediate win has wrong root perspective or mate distance");
        require(!early.complete && !early.score && early.depth==1 && std::string(early.status)=="short_mate" &&
                early.lastScore==forced.score,"short mate was mistaken for the target depth");
    }
    for(const auto& bad:{"pool 2 0 0","branch 1 0 1 0","root 0 0","pool 1 225","pool 0 extra",
                         "pool 9 0 157 1 189 2 104 3 161 4","branch 2 0 2 1","bogus 0"}) {
        bool rejected=false;
        try { (void)parse(bad); } catch(const std::runtime_error&) { rejected=true; }
        require(rejected,"invalid request was accepted");
    }
}
}

int main(int argc,char** argv) {
    std::size_t lineNumber=0;
    try {
        SearchRegression probe;
        if(argc==2 && std::string(argv[1])=="--selftest") {
            selftest(probe);
            std::cout<<"{\"selftest\":true}\n";
            return 0;
        }
        require(argc==1,"expected stdin commands or --selftest");
        for(std::string line;std::getline(std::cin,line);) {
            ++lineNumber;
            const auto q=parse(line);
            std::ostringstream out;
            if(q.kind=="pool") pools(out,q.board);
            else write(out,q,q.kind=="root" ? probe.root(q.board,q.depth,MaxMs)
                                             : probe.branch(q.board,q.move,q.depth,MaxMs));
            std::cout<<out.str()<<std::endl;
        }
        require(!std::cin.bad(),"input failure");
    } catch(const std::exception& e) {
        std::cout<<"{\"error\":true,\"line\":"<<lineNumber<<"}\n";
        std::cerr<<e.what()<<'\n';
        return 2;
    }
    return 0;
}
