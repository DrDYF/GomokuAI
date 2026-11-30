#include "ai/AIEngine.h"
#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
void check(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
struct Fixed final : RootPolicy {
    Point top{0,0};
    bool success=true;
    mutable int calls=0;
    bool infer(const Board&,Stone,std::array<float,225>& out,std::chrono::steady_clock::time_point,
               const std::atomic<bool>*) const override {
        ++calls;
        if(!success) return false;
        out.fill(0);
        out[top.y*15+top.x]=10;
        return true;
    }
};
Board make(std::initializer_list<Point> sequence) {
    Board b;
    for(auto p:sequence) check(b.place(p,b.getCurrentPlayer()),"fixture");
    return b;
}
bool has(const SearchResult& r,Point p) {
    return std::any_of(r.lastRoot.begin(),r.lastRoot.end(),[&](const auto& x){return x.move==p;});
}
}
int main() {
    const Board quiet=make({{7,7},{8,7},{6,6}});
    SearchOptions o;
    o.maxDepth=2; o.captureRoot=true; o.vcf=false;
    auto get=[&](const Board& b){
        auto engine=std::make_unique<AIEngine>();
        return engine->think(b,3000,nullptr,o);
    };
    const auto original=get(quiet);
    Fixed fixed; o.rootPolicy=&fixed;
    const auto added=get(quiet);
    check(fixed.calls==1 && added.depth==2 && has(added,{0,0}) && !has(original,{0,0}),"missing nomination");
    check(added.lastRoot.size()==original.lastRoot.size()+1,"replaced classic candidate");
    for(const auto& x:original.lastRoot) check(has(added,x.move),"lost classic move");
    fixed.top=original.move;
    const auto duplicate=get(quiet);
    check(duplicate.lastRoot.size()==original.lastRoot.size() && duplicate.score==original.score &&
          duplicate.move==original.move,"duplicate changed result");
    fixed.success=false;
    const auto fallback=get(quiet);
    check(fallback.move==original.move && fallback.score==original.score,"failed inference changed search");
    fixed.calls=0; fixed.success=true;
    const auto attack=make({{4,7},{0,1},{5,7},{0,3},{6,7},{0,5},{7,7},{1,2}});
    check(get(attack).reason==SearchReason::ImmediateWin && fixed.calls==0,"immediate win bypass");
    const auto block=make({{4,7},{3,7},{5,7},{0,2},{6,7},{1,4},{7,7}});
    check(get(block).move==Point(8,7) && fixed.calls==0,"forced block bypass");
    const auto fork=make({{6,7},{3,1},{7,7},{4,1},{8,7},{5,1},{14,14}});
    o.filterDefense=true;
    check(get(fork).threatRestricted && fixed.calls==0,"neural entered restricted root");
    o.filterDefense=false;
    get(fork);
    check(fixed.calls==0,"neural entered forcing root");
    std::atomic<bool> cancel{true};
    auto engine=std::make_unique<AIEngine>();
    check(engine->think(quiet,60,&cancel,o).status==SearchStatus::Cancelled && fixed.calls==0,"cancel bypass");
}
