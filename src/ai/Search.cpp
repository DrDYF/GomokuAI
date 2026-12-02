#include "Search.h"
#include "QuiescentOrder.h"
#include <algorithm>
#include <cstdlib>
#ifdef GOMOKU_NEURAL
#include <cmath>
#endif
#include <utility>

namespace { constexpr int INF=SearchScore::Infinity; }
Searcher::Searcher(Evaluator& e,MoveGenerator& m):evaluator_(e),moveGen_(m),tt_(64) {}
InitiativeSelection Searcher::initiativeMoves(const Board& board,Stone color,int width) {
    auto selected=moveGen_.pickInitiativeMoves(board,color,width);
    ++stats_.initiativeNodes;
    if(selected.phase==InitiativePhase::AnswerFork) ++stats_.forkResponseNodes;
    return selected;
}
bool Searcher::expired() {
#ifdef GOMOKU_NEURAL
    if(options_.auditNodeLimit && nodes_+stats_.quiescenceNodes>=options_.auditNodeLimit) timeUp_=true;
#endif
    if((cancel_ && cancel_->load()) || std::chrono::steady_clock::now()>=deadline_) timeUp_=true;
    return timeUp_;
}
void Searcher::orderMoves(const Board& board,std::vector<Point>& moves,Stone color,int ply,Point ttMove,
                          bool generated,const MoveMask* priority,InitiativePhase phase) {
    // 对方可造双胜点时，旧排序会把普通堵点排到我方双胜反击之前。
    if(!options_.heuristics || moves.size()<2 || phase==InitiativePhase::AnswerFork) return;
    std::array<int,225> tiers{};
    std::array<int,225> scores{};
    const int own=color==Stone::Black?0:1;
    for(Point p:moves) {
        const auto& analysis=generated ? evaluator_.readGeneratedAnalysis(board,p) : evaluator_.analyzeMove(board,p);
        const int attack=analysis[own].score, defense=analysis[1-own].score;
        int tier=analysis[own].five ? 0 : analysis[1-own].five ? 1 :
                 analysis[1-own].fours>0 ? 2 : analysis[own].fours>0 ? 3 : 6;
        // Quiet TT/killer moves are useful, but never outrank direct wins,
        // immediate blocks, or four-making/ four-blocking tactical tiers.
        if(tier==6 && p==ttMove) tier=4;
        else if(tier==6 && ply<64 && (p==killers_[ply][0] || p==killers_[ply][1])) tier=5;
        const int id=p.y*15+p.x;
        tiers[id]=tier;
        scores[id]=attack+defense*11/10;
    }
    std::stable_sort(moves.begin(),moves.end(),[&](Point a,Point b) {
        const int ia=a.y*15+a.x, ib=b.y*15+b.x;
        if(priority && priority->test(ia)!=priority->test(ib)) return priority->test(ia);
        if(tiers[ia]!=tiers[ib]) return tiers[ia]<tiers[ib];
        if(tiers[ia]<=3 && scores[ia]!=scores[ib]) return scores[ia]>scores[ib];
        if(tiers[ia]==6) {
            const int ha=history_[own][ia], hb=history_[own][ib];
            if(ha!=hb) return ha>hb;
        }
        return false;
    });
    const int firstId=moves.front().y*15+moves.front().x;
    if(tiers[firstId]<=3) ++stats_.tacticalPriorityFirst;
    if(ply<64 && tiers[firstId]==5) ++stats_.killerHits;
}
void Searcher::recordCutoff(Point move,Stone color,int depth,int ply) {
    if(!options_.heuristics) return;
    if(ply<64 && killers_[ply][0]!=move) { killers_[ply][1]=killers_[ply][0]; killers_[ply][0]=move; }
    int& value=history_[color==Stone::Black?0:1][move.y*15+move.x];
    value=std::min(1000000,value+depth*depth);
    ++stats_.historyUpdates;
}
int Searcher::childScore(Board& board,Stone color,int depth,int alpha,int beta,int ply,bool first,bool extended) {
    if(first || !options_.pvs) return -negamax(board,color,depth,-beta,-alpha,ply,extended);
    ++stats_.nullWindowProbes;
    int score=-negamax(board,color,depth,-alpha-1,-alpha,ply,extended);
#ifdef GOMOKU_ROOT_TRACE
    if(ply==1 && options_.rootTrace && !timeUp_)
        options_.rootTrace->scouted(score,score>alpha && score<beta);
#endif
    if(!timeUp_ && score>alpha && score<beta) {
        ++stats_.researches;
        score=-negamax(board,color,depth,-beta,-alpha,ply,extended);
    }
    return score;
}
SearchResult Searcher::search(const Board& board,Stone color,int timeLimitMs,const std::atomic<bool>* cancel,
                              SearchOptions options,const RootSearchPlan* plan) {
    cancel_=cancel; nodes_=0; timeUp_=false; options_=options; stats_=SearchStats{};
#ifdef GOMOKU_ROOT_TRACE
    if(options_.rootTrace) options_.rootTrace->reset();
#endif
    options_.quiescenceDepth=std::clamp(options_.quiescenceDepth,0,8);
    const int leafMode=options_.quiescence ? options_.quiescenceDepth+(options_.threatEvasion?16:0) : -1;
    const int reductionLimit=options_.reduceQuiet ? std::clamp(options_.reductionLimit,0,2) : 0;
    bool leafChanged=false;
#ifdef GOMOKU_NEURAL
    if(options_.valueScale<=0) options_.leafValue=nullptr;
    const LeafValue* model=options_.leafValue;
    const int scale=model ? options_.valueScale : 0, maxPly=model ? options_.valueMaxPly : 0;
    leafChanged=model!=ttValueModel_ || scale!=ttValueScale_ || maxPly!=ttValueMaxPly_;
    ttValueModel_=model; ttValueScale_=scale; ttValueMaxPly_=maxPly;
    if(model!=cachedModel_) { valueCache_.assign(model ? (1u<<16) : 0u,ValueSlot{}); cachedModel_=model; }
    valueCalls_=valueHits_=valueFailures_=valueSkips_=valueMicros_=0;
    searchStart_=std::chrono::steady_clock::now();
#endif
    if(leafChanged || leafMode!=ttQuiescenceDepth_ || ttReduction_!=options_.reduceQuiet ||
       ttReductionLimit_!=reductionLimit) {
        tt_.clear();
        ttQuiescenceDepth_=leafMode;
        ttReduction_=options_.reduceQuiet;
        ttReductionLimit_=reductionLimit;
    }
    killers_={}; history_={};
    deadline_=plan ? plan->deadline : std::chrono::steady_clock::now()+std::chrono::milliseconds(std::max(1,timeLimitMs));
    SearchResult result;
    if(board.checkWin()!=Stone::Empty || board.getHistory().size()==225) { result.status=SearchStatus::Terminal; return result; }
    if(cancel_ && cancel_->load()) { result.status=SearchStatus::Cancelled; return result; }
    const auto tailPolicy=options_.rapfiDefense ? MoveTailPolicy::RapfiDefense :
        options_.defendOpenFour ? MoveTailPolicy::DefendOpenFour : MoveTailPolicy::Standard;
    auto candidates=options_.initiativePicker ? initiativeMoves(board,color,options_.rootCandidates).moves :
        moveGen_.generateMoves(board,color,options_.rootCandidates,MoveTierMode::Structural,
                               nullptr,nullptr,tailPolicy);
    if(plan && plan->allowed.any()) {
        // 防守集合是硬约束；候选生成的名额不得再次裁掉其中的合法着。
        auto remaining=plan->allowed;
        candidates.erase(std::remove_if(candidates.begin(),candidates.end(),[&](Point p) {
            const int id=p.y*15+p.x;
            if(!remaining.test(id)) return true;
            remaining.reset(id);
            return false;
        }),candidates.end());
        for(int i=0;i<225;++i) if(remaining.test(i) && board.at({i%15,i/15})==Stone::Empty)
            candidates.emplace_back(i%15,i/15);
    }
    if(candidates.empty()) {
        for(int y=0;y<15 && candidates.empty();++y) for(int x=0;x<15;++x)
            if(board.at(Point(x,y))==Stone::Empty) { candidates.push_back(Point(x,y)); break; }
        result.reason=SearchReason::Fallback;
    }
    if(candidates.empty()) { result.status=SearchStatus::NoLegalMove; return result; }
    result.move=candidates.front(); result.status=SearchStatus::Move;
    evaluator_.beginPosition(board);
    using Clock=std::chrono::steady_clock;
    const auto micros=[](Clock::duration d){return std::chrono::duration_cast<std::chrono::microseconds>(d).count();};
#ifdef GOMOKU_NEURAL
    if(options_.rootPolicy && candidates.size()>1 && !(plan && plan->allowed.any())) {
        const auto before=Clock::now();
        const auto until=std::min(before+std::chrono::milliseconds(10),before+(deadline_-before)/20);
        bool quiet=true;
        // 根部的强迫着可能在候选截断之外；检查两色所有邻近空点，而非只看前十六着。
        board.forEachCandidate([&](Point p) {
            if(!quiet || Clock::now()>=until || (cancel_ && cancel_->load())) { quiet=false; return; }
            const auto& a=evaluator_.analyzeMove(board,p);
            for(const auto& side:a)
                if(side.five || side.fours || side.threes>=2) quiet=false;
        });
        result.neuralState="tactical";
        std::array<float,225> logits;
        if(Clock::now()>=until) result.neuralState="budget";
        else if(quiet) {
            result.neuralState="fallback";
            if(options_.rootPolicy->infer(board,color,logits,until,cancel_) && Clock::now()<until &&
               !(cancel_ && cancel_->load()) && std::all_of(logits.begin(),logits.end(),[](float v){return std::isfinite(v);})) {
                Point top;
                for(int i=0;i<225;++i) {
                    const Point p{i%15,i/15};
                    if(board.at(p)==Stone::Empty && (!top.isValid() || logits[i]>logits[top.y*15+top.x])) top=p;
                }
                if(top.isValid()) {
                    result.neuralMove=top;
                    result.neuralState="duplicate";
                    if(std::find(candidates.begin(),candidates.end(),top)==candidates.end()) {
                        candidates.push_back(top);
                        result.neuralState="added";
                    }
                }
            }
        }
        result.neuralMicros=micros(Clock::now()-before);
    }
#endif
    const auto mainStart=Clock::now();
    std::vector<RootAssessment> pendingRoot;
    if(options_.captureRoot) pendingRoot.reserve(candidates.size());
    for(int depth=1;depth<=std::clamp(options_.maxDepth,1,60) && !expired();++depth) {
        const auto layerStart=options_.stopBeforeNext ? Clock::now() : mainStart;
        const auto priorNodes=nodes_+stats_.quiescenceNodes;
        if(options_.stopBeforeNext && !result.completed.empty()) {
            const auto& last=result.completed.back();
            const auto previous=result.completed.size()>1 ? result.completed[result.completed.size()-2].nodes : 0;
            if(options_.stopBeforeNext(previous,last.nodes,last.micros,micros(layerStart-mainStart),
                                       micros(deadline_-layerStart))) {
                result.predictedStop=true;
                break;
            }
        }
        if(options_.rootOrdering) {
            auto previous=std::find(candidates.begin(),candidates.end(),result.move);
            if(previous!=candidates.end()) std::rotate(candidates.begin(),previous,previous+1);
        }
#ifdef GOMOKU_ROOT_TRACE
        if(options_.rootTrace) options_.rootTrace->begin(depth,candidates);
#endif
        Board position=board;
        pendingRoot.clear();
        int alpha=-INF,beta=INF,score=-INF;
        Point best=candidates.front(); bool first=true;
        for(Point move:candidates) {
            if(expired()) break;
            if(!position.place(move,color)) continue;
            evaluator_.makeMove(position,move);
            Stone opponent=color==Stone::Black?Stone::White:Stone::Black;
#ifdef GOMOKU_ROOT_TRACE
            if(options_.rootTrace) options_.rootTrace->enter(move,alpha,beta,!first && options_.pvs);
#endif
            int value=childScore(position,opponent,depth-1,alpha,beta,1,first);
            position.undo(); evaluator_.unmakeMove();
            if(timeUp_) break;
#ifdef GOMOKU_ROOT_TRACE
            if(options_.rootTrace) options_.rootTrace->returned(value);
#endif
            first=false;
            if(options_.captureRoot) pendingRoot.push_back({move,value,value<=alpha});
            if(value>score) { score=value; best=move; }
            alpha=std::max(alpha,value);
        }
        // 末个子节点返回和回滚也会花时间；截止之后不发布这一层。
        if(expired()) break;
#ifdef GOMOKU_ROOT_TRACE
        if(options_.rootTrace) options_.rootTrace->commit();
#endif
        result.move=best; result.score=score; result.depth=depth;
        if(options_.captureRoot) result.lastRoot.swap(pendingRoot);
        if(options_.stopBeforeNext)
            result.completed.push_back({depth,best,score,nodes_+stats_.quiescenceNodes-priorNodes,
                                         micros(Clock::now()-layerStart)});
        // Only an immediate win or a next-turn double winning point is exact
        // at the root. Longer mate scores come from capped candidate search;
        // keep deepening to allow omitted defensive resources to surface.
        // AIEngine handles independently proven VCF wins before this search.
        if(score>=SearchScore::Mate-3) break;
    }
    result.nodes=nodes_+stats_.quiescenceNodes;
    result.quiescenceNodes=stats_.quiescenceNodes;
    result.reducedProbes=stats_.reducedProbes;
    result.verifiedProbes=stats_.verifiedProbes;
    result.forcedExtensions=stats_.forcedExtensions;
    result.quiescentReplies=stats_.quiescentReplies;
#ifdef GOMOKU_NEURAL
    result.valueCalls=valueCalls_; result.valueCacheHits=valueHits_; result.valueFailures=valueFailures_;
    result.valueSkips=valueSkips_; result.valueMicros=valueMicros_;
#endif
    if(cancel_ && cancel_->load()) { result.move=Point{}; result.status=SearchStatus::Cancelled; }
    return result;
}
int Searcher::leafScore(Board& board,Stone color,int ply) {
    constexpr int Bound=SearchScore::Mate/2;
    const int classic=std::clamp(evaluator_.evaluate(board,color),-Bound,Bound);
#ifdef GOMOKU_NEURAL
    const LeafValue* model=options_.leafValue;
    if(!model || ply>options_.valueMaxPly) return classic;
    using Clock=std::chrono::steady_clock;
    const Point last=board.getLastMove();
    // 编码含最后一手平面，键里也要带上，否则同盘不同末手会读到别人的分。
    std::uint64_t key=board.getHash()^(color==Stone::White ? 0x9e3779b97f4a7c15ULL : 0ULL);
    key^=(static_cast<std::uint64_t>(last.isValid() ? last.y*15+last.x+1 : 0)+1)*0xbf58476d1ce4e5b9ULL;
    key|=1;
    ValueSlot& slot=valueCache_[key&(valueCache_.size()-1)];
    float v=0;
    if(slot.used && slot.key==key) { v=slot.value; ++valueHits_; }
    else {
        const auto now=Clock::now();
        const long long spent=std::chrono::duration_cast<std::chrono::microseconds>(now-searchStart_).count();
        if(valueMicros_*100>static_cast<long long>(options_.valueSharePercent)*std::max(1LL,spent)) {
            ++valueSkips_;
            return classic;
        }
        const bool ok=model->value(board,color,v) && std::isfinite(v);
        valueMicros_+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-now).count();
        ++valueCalls_;
        if(!ok) { ++valueFailures_; return classic; }
        slot={key,v,true};
    }
    const long long mixed=static_cast<long long>(classic)+
        static_cast<long long>(std::llround(static_cast<double>(v)*options_.valueScale));
    return static_cast<int>(std::clamp<long long>(mixed,-Bound,Bound));
#else
    (void)ply;
    return classic;
#endif
}
int Searcher::quiesce(Board& board,Stone color,int alpha,int beta,int ply,int remaining) {
    ++stats_.quiescenceNodes;
    if(expired()) return 0;

    const Stone winner=board.checkWin();
    if(winner!=Stone::Empty)
        return winner==color ? SearchScore::Mate-ply : -SearchScore::Mate+ply;
    if(board.getHistory().size()==225) return 0;

    const Stone opponent=color==Stone::Black ? Stone::White : Stone::Black;
    const int ownIndex=color==Stone::Black ? 0 : 1;
    std::array<std::array<int,2>,225> candidateScores;
    const auto candidates=collectQuiescentScores(board,evaluator_,candidateScores);
    if(expired()) return 0;
    if(candidates.empty())
        return leafScore(board,color,ply);

    std::vector<Point> ownWins;
    std::vector<Point> opponentWins;
    std::vector<ScoredMove> forcing;
    ownWins.reserve(4); opponentWins.reserve(4); forcing.reserve(12);
    for(Point move:candidates) {
        const auto& scores=candidateScores[move.y*15+move.x];
        const int attack=scores[ownIndex];
        const int defense=scores[1-ownIndex];
        if(attack>=ShapeScore::FIVE) ownWins.push_back(move);
        if(defense>=ShapeScore::FIVE) opponentWins.push_back(move);
        else if(attack>=ShapeScore::BLOCKED_FOUR || defense>=ShapeScore::BLOCKED_FOUR)
            forcing.push_back({move,attack+defense*11/10});
    }
    if(!ownWins.empty()) return SearchScore::Mate-(ply+1);
    if(opponentWins.size()>1) return -SearchScore::Mate+(ply+2);

    // A unique immediate win must be answered; stand-pat would represent an
    // illegal pass here. At the extension boundary, make the forced block and
    // evaluate the resulting position rather than growing without bound.
    if(opponentWins.size()==1) {
        const Point block=opponentWins.front();
        if(expired() || !board.place(block,color)) return 0;
        evaluator_.makeMove(board,block);
        ++stats_.forcedBlocks;
        int value;
        // 必应手本身没有产生新冲四，继续走完它才能看到攻击是否真的结束。
        if(options_.rapfiDefense && ply<63) {
            ++stats_.quiescentReplies;
            value=-quiesce(board,opponent,-beta,-alpha,ply+1,remaining);
        } else if(remaining>0 && ply<63) value=-quiesce(board,opponent,-beta,-alpha,ply+1,remaining-1);
        else value=-leafScore(board,opponent,ply+1);
        board.undo(); evaluator_.unmakeMove();
        return value;
    }

    bool mustEvade=false;
    if(options_.threatEvasion) for(Point move:candidates) {
        if(evaluator_.moveThreats(board,move)[1-ownIndex].decisiveThreat()) mustEvade=true;
    }
    const int standPat=leafScore(board,color,ply);
    if(remaining<=0 || ply>=63) return standPat;
    if(mustEvade) {
        // No fictitious pass when the opponent can create a decisive four.
        // The forcing list includes both endpoint prevention and counter-fours.
        ++stats_.threatEvasions;
    } else {
        if(forcing.empty() || standPat>=beta) return standPat;
        if(standPat>alpha) alpha=standPat;
    }
    sortQuiescentMoves(forcing,candidateScores,ownIndex);

    int best=mustEvade ? -INF : standPat;
    for(const ScoredMove& candidate:forcing) {
        if(expired()) return 0;
        const Point move=candidate.move;
        if(!board.place(move,color)) continue;
        evaluator_.makeMove(board,move);
        ++stats_.forcingMoves;
        int score;
        const Stone next=opponent;
        if(board.checkWin()==color) score=SearchScore::Mate-(ply+1);
        else score=-quiesce(board,next,-beta,-alpha,ply+1,remaining-1);
        board.undo(); evaluator_.unmakeMove();
        if(timeUp_) return 0;
        if(score>best) best=score;
        if(score>alpha) alpha=score;
        if(alpha>=beta) break;
    }
    return best;
}

int Searcher::negamax(Board& board,Stone color,int depth,int alpha,int beta,int ply,bool extended) {
    if(expired()) return 0;
    Stone winner=board.checkWin();
    if(winner!=Stone::Empty) { ++nodes_; return winner==color ? SearchScore::Mate-ply : -SearchScore::Mate+ply; }
    if(board.getHistory().size()==225) { ++nodes_; return 0; }
    if(depth<=0) {
        if(options_.quiescence) return quiesce(board,color,alpha,beta,ply,options_.quiescenceDepth);
        ++nodes_;
        return leafScore(board,color,ply);
    }
    ++nodes_;
    const bool staged=!options_.initiativePicker && (options_.defendOpenFour || options_.rapfiDefense);
    const bool retainAll=!options_.initiativePicker && options_.retainForcingFours && !staged;
    const bool retainReply=!options_.initiativePicker && !retainAll && options_.retainFourThreeReply && ply==1;
    uint64_t hash=board.getHash()^(color==Stone::White ? 0x9e3779b97f4a7c15ULL : 0ULL);
    // 候选不同的节点不能共用分数界，尤其是换手后同一盘面移到了另一层时。
    if(retainReply) hash^=0xd1b54a32d192ed03ULL;
    if(retainAll) hash^=0x94d049bb133111ebULL;
    if(staged) hash^=0xbf58476d1ce4e5b9ULL;
    if(options_.initiativePicker) hash^=0x243f6a8885a308d3ULL;
    // 同一盘面若已用完这一条线的延伸，不能借用还能延伸时的分数界。
    if(options_.rapfiDefense) hash^=extended ? 0xa0761d6478bd642fULL : 0xe7037ed1a0b428dbULL;
    int ttScore; Point ttMove; TTEntry::Flag ttFlag;
    const int originalAlpha=alpha;
    if(tt_.probe(hash,depth,ttScore,ttMove,ttFlag,ply)) {
        if(ttFlag==TTEntry::EXACT) return ttScore;
        if(ttFlag==TTEntry::ALPHA && ttScore<=alpha) return ttScore;
        if(ttFlag==TTEntry::BETA && ttScore>=beta) return ttScore;
    }
    Point omittedFourThree;
    MoveMask priority;
    const auto tailPolicy=options_.rapfiDefense ? MoveTailPolicy::RapfiDefense :
                          staged ? MoveTailPolicy::DefendOpenFour :
                          retainAll ? MoveTailPolicy::KeepForcingFours : MoveTailPolicy::Standard;
    InitiativePhase phase=InitiativePhase::Ordinary;
    std::vector<Point> moves;
    if(options_.initiativePicker) {
        auto selected=initiativeMoves(board,color,12);
        phase=selected.phase;
        moves=std::move(selected.moves);
    } else {
        moves=moveGen_.generateMoves(board,color,12,MoveTierMode::Structural,nullptr,
                                    retainReply ? &omittedFourThree : nullptr,tailPolicy,staged ? &priority : nullptr);
    }
    if(expired()) return 0;
    if(moves.empty()) return 0;
    const int own=color==Stone::Black?0:1;
    const bool generated=&moveGen_.evaluator_==&evaluator_;
    std::vector<Point> blocks;
    MoveMask quiet;
    bool allowReduction=options_.reduceQuiet && options_.pvs && ply>=2 && depth>=4 &&
                        beta==alpha+1 && phase==InitiativePhase::Ordinary && priority.none();
    for(Point move:moves) {
        const auto& scores=generated ? evaluator_.readGeneratedAnalysis(board,move) : evaluator_.analyzeMove(board,move);
        if(scores[own].score>=ShapeScore::FIVE) {
            ++stats_.forcedPrunes;
            return SearchScore::Mate-(ply+1);
        }
        if(scores[1-own].score>=ShapeScore::FIVE) blocks.push_back(move);
        if(allowReduction) {
            const auto& enemy=scores[1-own];
            if(enemy.openFours || enemy.fours>1 || (enemy.fours && enemy.threes)) allowReduction=false;
            else if(!enemy.fours && !enemy.threes && !scores[own].fours && !scores[own].threes)
                quiet.set(move.y*15+move.x);
        }
        if(options_.initiativePicker && (scores[own].openFours || scores[own].fours>1))
            priority.set(move.y*BoardConst::SIZE+move.x);
    }
    if(blocks.size()>1) {
        ++stats_.forcedPrunes;
        return -SearchScore::Mate+(ply+2);
    }
    if(blocks.size()==1) {
        moves=blocks;
        ++stats_.forcedPrunes;
    } else if(omittedFourThree.isValid()) {
        moves.push_back(omittedFourThree);
    }
    const bool extend=options_.rapfiDefense && !extended && blocks.size()==1 && ply<63;
    const int childDepth=depth-1+static_cast<int>(extend);
    if(extend) ++stats_.forcedExtensions;
    tt_.probe(hash,0,ttScore,ttMove,ttFlag,ply);
    orderMoves(board,moves,color,ply,ttMove,generated,priority.any() ? &priority : nullptr,phase);
    int bestScore=-INF; Point bestMove=moves.front(); bool first=true;
    int ordinal=-1;
    for(Point move:moves) {
        ++ordinal;
        if(expired()) return 0;
        if(!board.place(move,color)) continue;
        evaluator_.makeMove(board,move);
        Stone opponent=color==Stone::Black?Stone::White:Stone::Black;
        const bool eligible=allowReduction && !first && blocks.empty() && move!=ttMove &&
            quiet.test(move.y*15+move.x) && (ply>=64 || (move!=killers_[ply][0] && move!=killers_[ply][1]));
        const int reduction=eligible ? std::clamp(options_.reduceQuiet(depth-1,ordinal),0,
                                                  std::min(ttReductionLimit_,depth-2)) : 0;
        int score;
        if(reduction) {
            ++stats_.reducedProbes;
            score=-negamax(board,opponent,childDepth-reduction,-alpha-1,-alpha,ply+1,extended);
            // 浅层有争夺价值或报出杀分，都不能拿来代替正常深度的结论。
            if(!timeUp_ && (score>alpha || std::abs(score)>=SearchScore::MateThreshold)) {
                ++stats_.verifiedProbes;
                score=childScore(board,opponent,childDepth,alpha,beta,ply+1,false,extended);
            }
        } else score=childScore(board,opponent,childDepth,alpha,beta,ply+1,first,extended || extend);
        board.undo(); evaluator_.unmakeMove();
        if(timeUp_) return 0;
        first=false;
        if(score>bestScore) { bestScore=score; bestMove=move; }
        alpha=std::max(alpha,score);
        if(alpha>=beta) { recordCutoff(move,color,depth,ply); break; }
    }
    TTEntry::Flag flag=bestScore<=originalAlpha ? TTEntry::ALPHA : bestScore>=beta ? TTEntry::BETA : TTEntry::EXACT;
    tt_.store(hash,depth,bestScore,bestMove,flag,ply);
    return bestScore;
}
