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
// 叶节点估值：返回轮到 side 走时 side 的胜负期望 (-1,1)；失败时搜索回退经典分。
struct LeafValue {
    virtual bool value(const Board&,Stone side,float& out) const=0;
protected:
    ~LeafValue()=default;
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
    long long vcfAttacksTried=0, vcfMicros=0;
    bool vcfRan=false, vcfAborted=false;
    long long elapsedMs=0; // 由调用方填写的墙钟耗时，用于棋谱
    long long threatNodes=0, threatWork=0;
    bool threatRestricted=false;
    bool predictedStop=false;
    long long reducedProbes=0, verifiedProbes=0, threatMicros=0;
    long long forcedExtensions=0, quiescentReplies=0;
    int provenPlies=0;
    std::vector<CompletedIteration> completed;
    std::vector<RootAssessment> lastRoot;
#ifdef GOMOKU_NEURAL
    Point neuralMove;
    const char* neuralState="bypass";
    long long neuralMicros=0;
    long long valueCalls=0, valueCacheHits=0, valueFailures=0, valueSkips=0, valueMicros=0;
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
    bool rankVCFAttacks=false;
    bool threatEvasion=false; // Experimental: slower in paired strength tests.
    bool retainFourThreeReply=true;
    bool retainForcingFours=false;
    bool defendOpenFour=false;
    bool rapfiDefense=false;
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
    // 叶分 = 经典分 + valueScale*网络值；valueScale=0 时不调用网络，与经典搜索逐位相同。
    const LeafValue* leafValue=nullptr;
    int valueScale=0;
    int valueMaxPly=64;
    // 网络累计耗时超过已用搜索时间的这一百分比后，其余叶节点暂用经典分，防止深度塌缩到个位。
    int valueSharePercent=100;
    long long auditNodeLimit=0; // 只由独立根审计工具设置，不接受比赛协议修改。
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
    long long forcedExtensions=0, quiescentReplies=0;
};
class Searcher {
public:
    Searcher(Evaluator& evaluator,MoveGenerator& moveGen);
    SearchResult search(const Board& board,Stone color,int timeLimitMs,const std::atomic<bool>* cancel=nullptr,
                        SearchOptions options=SearchOptions{},const RootSearchPlan* plan=nullptr);
    const SearchStats& stats() const { return stats_; }
private:
    friend struct SearchRegression;
    int negamax(Board& board,Stone color,int depth,int alpha,int beta,int ply,bool extended=false);
    int quiesce(Board& board,Stone color,int alpha,int beta,int ply,int remaining);
    int leafScore(Board& board,Stone color,int ply);
    int childScore(Board& board,Stone color,int depth,int alpha,int beta,int ply,bool first,bool extended=false);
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
#ifdef GOMOKU_NEURAL
    // 估值只依赖盘面、行动方和最后一手（编码含最后一手平面），跨搜索可复用；换模型时清空。
    struct ValueSlot { std::uint64_t key=0; float value=0; bool used=false; };
    std::vector<ValueSlot> valueCache_;
    const LeafValue* cachedModel_=nullptr;
    long long valueCalls_=0, valueHits_=0, valueFailures_=0, valueSkips_=0, valueMicros_=0;
    std::chrono::steady_clock::time_point searchStart_;
    // 叶分口径变了，旧置换表分数界就不再可比。
    const LeafValue* ttValueModel_=nullptr;
    int ttValueScale_=0, ttValueMaxPly_=0;
#endif
};
