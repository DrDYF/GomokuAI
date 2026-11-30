#pragma once

#include "PolicyNet.h"

namespace neural {
// GMVAL001：沿用 GMPOL001 的编码与卷积主干，逐格输出取全盘平均后过 tanh，
// 得到"轮到走的一方"的胜负期望，范围 (-1,1)。主干相同使训练反传可复用已做过数值校验的代码。
class ValueNet {
public:
    using Clock=PolicyNet::Clock;
    using Params=PolicyNet::Params;
    static constexpr const char* Magic="GMVAL001";

    bool load(const std::string& path);
    bool load(std::istream& bytes);
    bool loaded() const { return valid_; }
    bool evaluate(const Board& board,Stone side,float& value,
                  Clock::time_point deadline,const std::atomic<bool>* cancel=nullptr) const;
    const Params& params() const { return params_; }

    static bool parse(std::istream& bytes,Params& out);
    static bool write(const std::filesystem::path& path,const Params& params);
    // mean 为 tanh 之前的全盘平均，训练端求梯度要用。
    static bool forward(const Params& params,const PolicyNet::Input& input,PolicyNet::Activations& act,
                        double& mean,float& value,Clock::time_point deadline,const std::atomic<bool>* cancel=nullptr);
private:
    Params params_{};
    bool valid_=false;
};
}
