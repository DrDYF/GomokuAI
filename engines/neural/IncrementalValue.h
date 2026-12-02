#pragma once
#include "ValueNet.h"
#include <array>
#include <cstdint>

namespace neural {
// 每个搜索线程独占一个实例；构造时快照权重，换模型时不能复用激活。
class IncrementalValue {
public:
    explicit IncrementalValue(const ValueNet& net);
    bool evaluate(const Board& board,Stone side,float& out);
private:
    using Lanes=std::array<float,8>;
    static constexpr int N=BoardConst::SIZE, Pad=N+4;
    struct State {
        bool valid=false;
        std::array<unsigned char,Pad*Pad> cells{};
        std::array<Lanes,Pad*Pad> first{};
        std::array<float,N*N> logits{};
    };
    std::array<State,2> sides_{};
    std::array<std::array<Lanes,25>,5> firstWeights_;
    std::array<std::array<Lanes,8>,9> secondWeights_;
    Lanes b1_,b2_,head_;
    float bias_;
};
}
