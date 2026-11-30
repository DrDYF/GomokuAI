#pragma once
#include "core/Board.h"
#include "Evaluator.h"
#include "MoveGen.h"
#include "TranspositionTable.h"
#include <chrono>
#include <atomic>
#include <array>
#include <vector>
#ifdef GOMOKU_ROOT_TRACE
#include "RootTrace.h"
#endif

enum class SearchReason { Normal, Opening, ImmediateWin, ForcedDefense, MultipleThreatLoss, Fallback, VCFProof, ThreatProof };
enum class SearchStatus { Unavailable, Move, Terminal, Cancelled, NoLegalMove, Error };
struct CompletedIteration {
    int depth;
    Point move;
    int score;
    long long nodes, micros;
};
struct RootAssessment { Point move; int value; bool upperBound; };
using IterationStop=bool(*)(long long,long long,long long,long long,long long);
using QuietReduction=int(*)(int,int);
#ifdef GOMOKU_NEURAL
struct RootPolicy {
    virtual bool infer(const Board&,Stone,std::array<float,225>&,
                       std::chrono::steady_clock::time_point,const std::atomic<bool>*) const=0;
protected:
    ~RootPolicy()=default;
};
#endif
struct SearchResult {
    Point move;
    int score=0;
    int depth=0;
    long long nodes=0;
    SearchReason reason=SearchReason::Normal;
    SearchStatus status=SearchStatus::Unavailable;
    long long quiescenceNodes=0;
    long long vcfNodes=0;
    long long vcfWorkUnits=0;
    long long elapsedMs=0; // 由调用方填写的墙钟耗时，用于棋谱
    long long threatNodes=0, threatWork=0;
    bool threatRestricted=false;
    bool predictedStop=false;
    long long reducedProbes=0, verifiedProbes=0, threatMicros=0;
    int provenPlies=0;
    std::vector<CompletedIteration> completed;
    std::vector<RootAssessment> lastRoot;
#ifdef GOMOKU_NEURAL
    Point neuralMove;
    const char* neuralState="bypass";
    long long neuralMicros=0;
#endif
};
struct SearchOptions {
    int maxDepth=10;
    bool pvs=true;
    bool heuristics=true;
    bool rootOrdering=true;
    int rootCandidates=16;
    bool quiescence=true;
    int quiescenceDepth=4;
    bool vcf=true;
    int vcfMaxAttackMoves=8;
    int vcfWorkUnits=30000;
    int vcfTimeBudgetMs=100;
    bool threatEvasion=false; // Experimental: slower in paired strength tests.
    bool retainFourThreeReply=true;
    bool retainForcingFours=false;
    bool defendOpenFour=false;
    bool initiativePicker=false; // 开启后由同一提名器负责根部和内层，不叠加旧候选补丁。
    bool hybridTactics=false;
    bool proveAttack=false, filterDefense=false;
    int threatMs=500;
    IterationStop stopBeforeNext=nullptr;
    QuietReduction reduceQuiet=nullptr;
    int reductionLimit=2;
    bool captureRoot=false;
#ifdef GOMOKU_NEURAL
    const RootPolicy* rootPolicy=nullptr;
#endif
#ifdef GOMOKU_ROOT_TRACE
    RootTrace* rootTrace=nullptr;
#endif
};
struct RootSearchPlan {
    std::chrono::steady_clock::time_point deadline;
    MoveMask allowed;
};
struct SearchStats {
    long long nullWindowProbes=0, researches=0, killerHits=0, historyUpdates=0;
    long long quiescenceNodes=0, forcingMoves=0, forcedBlocks=0;
    long long tacticalPriorityFirst=0;
    long long threatEvasions=0, forcedPrunes=0;
    long long initiativeNodes=0, forkResponseNodes=0;
    long long reducedProbes=0, verifiedProbes=0;
};
class Searcher {
public:
    Searcher(Evaluator& evaluator,MoveGenerator& moveGen);
    SearchResult search(const Board& board,Stone color,int timeLimitMs,const std::atomic<bool>* cancel=nullptr,
                        SearchOptions options=SearchOptions{},const RootSearchPlan* plan=nullptr);
    const SearchStats& stats() const { return stats_; }
private:
    friend struct SearchRegression;
    int negamax(Board& board,Stone color,int depth,int alpha,int beta,int ply);
    int quiesce(Board& board,Stone color,int alpha,int beta,int ply,int remaining);
    int childScore(Board& board,Stone color,int depth,int alpha,int beta,int ply,bool first);
    void orderMoves(const Board& board,std::vector<Point>& moves,Stone color,int ply,Point ttMove,
                    bool generated=false,const MoveMask* priority=nullptr,
                    InitiativePhase phase=InitiativePhase::Ordinary);
    void recordCutoff(Point move,Stone color,int depth,int ply);
    InitiativeSelection initiativeMoves(const Board& board,Stone color,int width);
    bool expired();
    Evaluator& evaluator_;
    MoveGenerator& moveGen_;
    TranspositionTable tt_;
    long long nodes_=0;
    std::chrono::steady_clock::time_point deadline_;
    bool timeUp_=false;
    const std::atomic<bool>* cancel_=nullptr;
    SearchOptions options_;
    SearchStats stats_;
    int ttQuiescenceDepth_=-1;
    QuietReduction ttReduction_=nullptr;
    int ttReductionLimit_=0;
    std::array<std::array<Point,2>,64> killers_{};
    std::array<std::array<int,225>,2> history_{};
};
