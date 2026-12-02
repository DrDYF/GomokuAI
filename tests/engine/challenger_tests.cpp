#include "Policy.h"
#include "ai/AIEngine.h"
#include "regressions/four_three/cases.h"
#include <algorithm>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
void check(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
SearchOptions profile(const char* name) {
    SearchOptions o; check(challenger::configure(name,o),"unknown profile"); return o;
}
Board board(const std::vector<Point>& moves) {
    Board b;
    for(Point p:moves) check(b.place(p,b.getCurrentPlayer()) && b.checkWin()==Stone::Empty,"invalid fixture");
    return b;
}
void tactics() {
    auto engine=std::make_unique<AIEngine>();
    const Board white=board({{14,14},{6,7},{0,0},{8,7},{2,0},{7,6},{4,1},{7,8},{0,3}});
    for(const char* name:{"selective","defense","attack","challenge"}) {
        auto opt=profile(name); opt.maxDepth=2; opt.vcf=false;
        const auto r=engine->think(white,4000,nullptr,opt);
        check(r.status==SearchStatus::Move,"active position must yield a move");
        if(opt.proveAttack) {
            check(r.reason==SearchReason::ThreatProof && r.move==Point(7,7) &&
                  r.provenPlies==5 && r.depth==0 && r.completed.empty(),"white double three not proven");
        } else check(r.reason!=SearchReason::ThreatProof && !r.provenPlies,"defense-only reported own proof");
    }
    const Board fork=board({{6,7},{3,1},{7,7},{4,1},{8,7},{5,1},{14,14}});
    auto opt=profile("defense"); opt.maxDepth=1; opt.captureRoot=true; opt.vcf=false;
    const auto r=engine->think(fork,3000,nullptr,opt);
    check(r.threatRestricted && r.threatNodes==0 && !r.lastRoot.empty(),"defense-only must not run attack tree");
    const auto has=[&](Point p){return std::any_of(r.lastRoot.begin(),r.lastRoot.end(),[&](auto m){return m.move==p;});};
    check(has({2,1}) && !has({0,0}),"root filter discarded a remote counter-four or accepted a pass");
    auto limited=opt;
    limited.proveAttack=true;
    limited.vcfWorkUnits=1;
    const auto restricted=engine->think(fork,3000,nullptr,limited);
    check(restricted.threatWork==1 && restricted.threatRestricted && !restricted.provenPlies &&
          restricted.lastRoot.size()==r.lastRoot.size(),"unfinished attack invalidated a completed defense");
    for(const auto& choice:restricted.lastRoot) check(has(choice.move),"unfinished attack widened the defense");
    opt.threatMs=0;
    const auto off=engine->think(fork,3000,nullptr,opt);
    check(off.threatWork==0 && !off.threatRestricted,"zero tactical cap must disable the additional stage");
}
void search() {
    auto opt=profile("selective");
    check(opt.stopBeforeNext && opt.reduceQuiet && !opt.proveAttack && !opt.filterDefense,"wrong ablation");
    const auto challenge=profile("challenge"), rapfi=profile("rapfi-defense");
    check(!challenge.rapfiDefense && rapfi.rapfiDefense && challenge.proveAttack==rapfi.proveAttack &&
          challenge.filterDefense==rapfi.filterDefense && challenge.maxDepth==rapfi.maxDepth &&
          challenge.stopBeforeNext==rapfi.stopBeforeNext && challenge.reduceQuiet==rapfi.reduceQuiet &&
          challenge.threatMs==rapfi.threatMs,"Rapfi profile must not change the classic profile or its budgets");
    const auto attacker=profile("rapfi-attack");
    check(!challenge.rankVCFAttacks && !rapfi.rankVCFAttacks &&
          attacker.rankVCFAttacks && !attacker.rapfiDefense &&
          attacker.proveAttack==challenge.proveAttack && attacker.filterDefense==challenge.filterDefense &&
          attacker.vcfMaxAttackMoves==challenge.vcfMaxAttackMoves &&
          attacker.vcfWorkUnits==challenge.vcfWorkUnits && attacker.vcfTimeBudgetMs==challenge.vcfTimeBudgetMs,
          "Rapfi attack profile must isolate VCF stage selection at the original budgets");
    check(!opt.stopBeforeNext(10,70,1000,2000,4000),"soft stop prematurely consumed the budget");
    check(opt.stopBeforeNext(10,70,1000,4000,1000),"soft stop missed an unaffordable iteration");
    check(opt.reduceQuiet(2,10)==0 && opt.reduceQuiet(5,3)==0 && opt.reduceQuiet(5,8)>0,"reduction boundary");
    auto engine=std::make_unique<AIEngine>();
    const auto quiet=board({{7,7},{8,7},{6,5},{8,6},{7,5}});
    opt.maxDepth=8; opt.vcf=false; opt.captureRoot=true;
    const auto r=engine->think(quiet,20000,nullptr,opt);
    check(r.depth==8 && r.completed.size()==8 && r.reducedProbes>0 && r.verifiedProbes>0,
          "fixed-depth fixture did not exercise reduced and verified searches");
    check(!r.lastRoot.empty() && r.completed.back().move==r.move && r.completed.back().score==r.score,
          "published partial root result");
    for(const auto& f:FourThreeFixtures::Cases) {
        auto o=profile("challenge"); o.maxDepth=6; o.vcf=false; o.captureRoot=true;
        const auto x=engine->think(board(f.prefix),15000,nullptr,o);
        check(x.status==SearchStatus::Move && x.move!=f.losing && x.reason!=SearchReason::ThreatProof,
              "challenger chose a certified losing move");
    }
    auto stock=profile("baseline"); stock.maxDepth=5; stock.vcf=false;
    const auto switched=engine->think(quiet,5000,nullptr,stock);
    auto fresh=std::make_unique<AIEngine>();
    const auto reference=fresh->think(quiet,5000,nullptr,stock);
    check(switched.depth==5 && reference.depth==5 && switched.move==reference.move &&
          switched.score==reference.score && !switched.reducedProbes,"baseline reused selective TT bounds");
    opt.maxDepth=24;
    std::atomic<bool> cancel{false};
    auto pending=std::async(std::launch::async,[&]{return engine->think(quiet,30000,&cancel,opt);});
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    cancel=true;
    check(pending.wait_for(std::chrono::seconds(2))==std::future_status::ready,"late cancellation");
    const auto cancelled=pending.get();
    check(cancelled.status==SearchStatus::Cancelled && !cancelled.move.isValid(),"cancel published a move");
    auto clipped=engine->think(quiet,30,nullptr,opt);
    check(clipped.status==SearchStatus::Move && clipped.move.isValid() &&
          (clipped.depth==0 || (clipped.completed.back().depth==clipped.depth &&
           clipped.completed.back().move==clipped.move)),"deadline published an incomplete layer");
}
}
int main() {
    tactics(); search();
    std::cout<<"challenger tactical separation, guarded reduction, TT and deadline checks passed\n";
}
