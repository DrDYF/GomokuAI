#include "IncrementalValue.h"
#include "Policy.h"
#include "ai/Search.h"
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace {
struct Model final : LeafValue {
    neural::ValueNet net;
    std::unique_ptr<neural::IncrementalValue> incremental;
    bool value(const Board& b,Stone side,float& v) const override {
        return incremental ? incremental->evaluate(b,side,v) :
            net.evaluate(b,side,v,neural::ValueNet::Clock::time_point::max());
    }
};
}
int main(int argc,char** argv) {
    // 从标准输入读取经回执核验的历史，避免工具暗中换一盘或颠倒视角。
    if(argc!=7) { std::cerr<<"value_root_audit MODEL full|incremental|off DEPTH NODES X Y\n"; return 2; }
    try {
        const std::string mode=argv[2];
        Model model;
        if(!model.net.load(argv[1])) return 2;
        if(mode=="incremental") model.incremental=std::make_unique<neural::IncrementalValue>(model.net);
        else if(mode!="full" && mode!="off") return 2;
        const int depth=std::stoi(argv[3]); const long long nodes=std::stoll(argv[4]);
        const Point forced(std::stoi(argv[5]),std::stoi(argv[6]));
        if(depth<1 || depth>24 || nodes<1 || (!forced.isValid() && forced!=Point{})) return 2;
        Board b; int x,y;
        while(std::cin>>x) {
            if(!(std::cin>>y) || b.checkWin()!=Stone::Empty || !b.place({x,y},b.getCurrentPlayer())) return 2;
        }
        if(!std::cin.eof() || b.getHistory().empty() || b.checkWin()!=Stone::Empty ||
           (forced.isValid() && b.at(forced)!=Stone::Empty)) return 2;
        SearchOptions opt;
        challenger::configure("challenge",opt);
        opt.maxDepth=depth; opt.auditNodeLimit=nodes; opt.captureRoot=true;
        opt.stopBeforeNext=[](long long,long long,long long,long long,long long){return false;};
        if(mode!="off") { opt.leafValue=&model; opt.valueScale=3000; opt.valueSharePercent=100; }
        auto ev=std::make_unique<Evaluator>();
        MoveGenerator gen(*ev); Searcher search(*ev,gen);
        using Clock=std::chrono::steady_clock;
        RootSearchPlan plan{Clock::now()+std::chrono::seconds(60),{}};
        if(forced.isValid()) plan.allowed.set(forced.y*15+forced.x);
        const auto r=search.search(b,b.getCurrentPlayer(),60000,nullptr,opt,&plan);
        std::cout<<"{\"depth\":"<<r.depth<<",\"nodes\":"<<r.nodes<<",\"score\":"<<r.score
                 <<",\"move\":["<<r.move.x<<','<<r.move.y<<"],\"calls\":"<<r.valueCalls
                 <<",\"skips\":"<<r.valueSkips<<",\"fail\":"<<r.valueFailures<<",\"root\":[";
        bool first=true;
        for(auto c:r.lastRoot) {
            if(!first) std::cout<<',';
            first=false;
            std::cout<<"["<<c.move.x<<','<<c.move.y<<','<<c.value<<','<<(c.upperBound?"true":"false")<<"]";
        }
        std::cout<<"]}\n";
        return (r.valueFailures || r.valueSkips || Clock::now()>=plan.deadline) ? 1 : 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 2; }
}
