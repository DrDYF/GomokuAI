#pragma once
#include "MoveGen.h"
#include "VCFWinningPoints.h"
#include <atomic>
#include <chrono>

struct ThreatResult {
    Point win;
    int matePlies=0;
    long long nodes=0, work=0;
    MoveMask defenses;
};

class ThreatSearch {
public:
    using Clock=std::chrono::steady_clock;
    explicit ThreatSearch(Evaluator& evaluator):eval_(evaluator) {}
    ThreatResult run(const Board& source,Stone attacker,int attacks,int work,
                     Clock::time_point deadline,const std::atomic<bool>* cancel,
                     bool attack=true,bool defense=true);
private:
    int prove(Board& b,vcf_detail::WinningPoints& points,Stone attacker,int attacks,Point& best);
    int afterAttack(Board& b,vcf_detail::WinningPoints& points,Stone attacker,int attacks);
    bool tick();
    Evaluator& eval_;
    Clock::time_point deadline_;
    const std::atomic<bool>* cancel_=nullptr;
    ThreatResult result_;
    int workLimit_=0;
};
