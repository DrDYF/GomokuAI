#include "ai/AIEngine.h"
#include "ai/SearchText.h"
#ifdef GOMOKU_ROOT_TRACE
#include "ai/RootTrace.h"
#endif
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
constexpr int Side=BoardConst::SIZE, Cells=Side*Side;
int id(Point p) { return p.y*Side+p.x; }
void check(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
int number(std::string_view s,int low,int high) {
    int value=0;
    const auto parsed=std::from_chars(s.data(),s.data()+s.size(),value);
    check(parsed.ec==std::errc{} && parsed.ptr==s.data()+s.size() && value>=low && value<=high,"invalid integer");
    return value;
}
void endOfLine(std::istream& in) {
    std::string extra;
    check(!(in>>extra),"unexpected trailing input");
}
#ifdef GOMOKU_ROOT_TRACE
void layer(std::ostream& out,const RootTraceLayer& layer,bool complete) {
    if(layer.depth==0) { out<<"null"; return; }
    out<<std::boolalpha<<"{\"depth\":"<<layer.depth<<",\"complete\":"<<complete<<",\"order\":[";
    for(std::size_t i=0;i<layer.order.size();++i) {
        if(i) out<<',';
        out<<id(layer.order[i]);
    }
    out<<"],\"visits\":[";
    const auto val=[](std::optional<int> v) { return v ? std::to_string(*v) : std::string("null"); };
    for(std::size_t i=0;i<layer.visits.size();++i) {
        const auto& v=layer.visits[i];
        if(i) out<<',';
        const int firstBeta=v.scout ? v.alpha+1 : v.beta;
        out<<"{\"move\":"<<id(v.move)<<",\"alpha\":"<<v.alpha<<",\"beta\":"<<v.beta
           <<",\"scout\":"<<v.scout<<",\"researched\":"<<v.researched<<",\"narrow\":"<<val(v.narrow)
           <<",\"value\":"<<val(v.value)<<",\"bound\":\""<<v.bound()<<"\",\"first_window\":["<<v.alpha
           <<','<<firstBeta<<"],\"window\":["<<v.alpha<<','<<(v.researched?v.beta:firstBeta)<<"]}";
    }
    out<<"]}";
}
#endif
}

int main(int argc,char** argv) {
    std::size_t lineNo=0;
    try {
        check(argc==2 || argc==3,"expected budget_ms [max_depth]");
        const int budget=number(argv[1],1,std::numeric_limits<int>::max());
        SearchOptions options;
        if(argc==3) options.maxDepth=number(argv[2],1,60);
#ifdef GOMOKU_ROOT_TRACE
        RootTrace trace;
        options.rootTrace=&trace;
#endif
        auto engine=std::make_unique<AIEngine>();
        std::vector<Point> previous;
        for(std::string line;std::getline(std::cin,line);) {
            ++lineNo;
            std::istringstream in(line);
            std::string token;
            check(static_cast<bool>(in>>token),"empty request");
            if(token=="new") {
                endOfLine(in); previous.clear();
                engine.reset(); engine=std::make_unique<AIEngine>();
                std::cout<<"{\"status\":\"new\"}"<<std::endl;
                continue;
            }
            const int n=number(token,0,Cells-1);
            Board b;
            for(int i=0;i<n;++i) {
                check(static_cast<bool>(in>>token),"incomplete history");
                const int k=number(token,0,Cells-1);
                check(b.place({k%Side,k/Side},b.getCurrentPlayer()),"illegal history");
            }
            endOfLine(in);
            check(b.checkWin()==Stone::Empty,"terminal history");
            const auto& history=b.getHistory();
            // previous 已含上次引擎落子；下一请求只能在它之后多一手合法应对。
            check(previous.empty() || (history.size()==previous.size()+1 &&
                  std::equal(previous.begin(),previous.end(),history.begin())),"game discontinuity: send new first");
            const auto start=std::chrono::steady_clock::now();
            const auto r=engine->think(b,budget,nullptr,options);
            const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
            check(r.status==SearchStatus::Move && r.move.isValid() && b.at(r.move)==Stone::Empty,"no legal result");
            previous=history; previous.push_back(r.move);
            std::cout<<"{\"status\":\""<<searchStatusName(r.status)<<"\",\"side\":"<<int(b.getCurrentPlayer())
                     <<",\"move\":"<<id(r.move)<<",\"reason\":\""<<searchReasonName(r.reason)<<"\",\"depth\":"<<r.depth
                     <<",\"score\":"<<r.score<<",\"nodes\":"<<r.nodes<<",\"quiescence_nodes\":"<<r.quiescenceNodes
                     <<",\"vcf_nodes\":"<<r.vcfNodes<<",\"vcf_work_units\":"<<r.vcfWorkUnits<<",\"search_us\":"<<us;
#ifdef GOMOKU_ROOT_TRACE
            std::cout<<",\"trace_enabled\":true,\"last\":"; layer(std::cout,trace.last,true);
            std::cout<<",\"pending\":"; layer(std::cout,trace.pending,false);
#else
            std::cout<<",\"trace_enabled\":false,\"last\":null,\"pending\":null";
#endif
            std::cout<<'}'<<std::endl;
        }
        check(!std::cin.bad(),"input failed");
        return 0;
    } catch(const std::exception& e) {
        if(lineNo) std::cout<<"{\"status\":\"error\",\"line\":"<<lineNo<<'}'<<std::endl;
        std::cerr<<e.what()<<'\n';
        return 2;
    }
}
