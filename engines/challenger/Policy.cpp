// SPDX-License-Identifier: GPL-3.0-or-later
// 改编自 iamlinxuhan/GomokuAI 0ed160b 的 cpp/src/search.cpp；来源和改动见 NOTICE.md。
#include "Policy.h"
#include "upstream/constants.h"
#include <algorithm>
#include <charconv>
#include <limits>
#include <set>

namespace challenger {
namespace {
bool stopBeforeNext(long long previous,long long nodes,long long lastUs,long long usedUs,long long leftUs) {
    if(leftUs<=0) return true;
    if(lastUs<=0 || usedUs<=0) return false;
    const double ebf=previous>0 ? double(nodes)/double(previous) : 3.0;
    const double predicted=lastUs*std::clamp(ebf,1.5,8.0);
    return usedUs >= (double(usedUs)+leftUs)*gomoku::TIME_SOFT_MIN_USED &&
           predicted > leftUs*gomoku::TIME_SOFT_MUL;
}

int reduction(int normalDepth,int index) {
    if(normalDepth<gomoku::LMR_MIN_DEPTH || index<4) return 0;
    const int r=1+(index>=gomoku::LMR_MORE_MOVES)+(normalDepth>=gomoku::LMR_DEEP);
    // 本方内层候选已裁剪，不能再照搬宽树里的最大降幅。
    return std::min({r,2,normalDepth-1});
}
}

bool configure(std::string_view name,SearchOptions& options) {
    SearchOptions base;
    if(name=="baseline") { options=base; return true; }
    const bool rapfiDefense=name=="rapfi-defense", rapfiAttack=name=="rapfi-attack";
    const bool challenge=name=="challenge" || rapfiDefense || rapfiAttack;
    if(name!="deep" && name!="selective" && name!="attack" && name!="defense" && !challenge)
        return false;
    base.maxDepth=24;
    base.stopBeforeNext=stopBeforeNext;
    if(name!="deep") base.reduceQuiet=reduction;
    base.proveAttack=name=="attack" || challenge;
    base.filterDefense=name=="defense" || challenge;
    base.rapfiDefense=rapfiDefense;
    base.rankVCFAttacks=rapfiAttack;
    options=base;
    return true;
}

bool parse(int argc,char** argv,SearchOptions& options,std::string& name,int* seconds) {
    name="challenge";
    std::set<std::string_view> seen;
    for(int i=1;i<argc;i+=2) {
        if(i+1>=argc || !seen.insert(argv[i]).second) return false;
        if(std::string_view(argv[i])=="--profile") name=argv[i+1];
    }
    if(!configure(name,options)) return false;
    for(int i=1;i<argc;i+=2) {
        const std::string_view key=argv[i],s=argv[i+1];
        if(key=="--profile") continue;
        int v=0;
        const auto r=std::from_chars(s.data(),s.data()+s.size(),v);
        if(r.ec!=std::errc{} || r.ptr!=s.data()+s.size()) return false;
        if(key=="--think-seconds" && seconds && v>=1 && v<=std::numeric_limits<int>::max()/1000) *seconds=v;
        else if(key=="--depth-cap" && options.stopBeforeNext && v>=1 && v<=32) options.maxDepth=v;
        else if(key=="--lmr-max" && options.reduceQuiet && v>=1 && v<=2) options.reductionLimit=v;
        else if(key=="--threat-ms" && (options.filterDefense || options.proveAttack) && v>=0 && v<=5000) options.threatMs=v;
        else if(key=="--root-audit" && (v==0 || v==1)) options.captureRoot=v!=0;
        else return false;
    }
    return true;
}
}
