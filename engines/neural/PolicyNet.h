#pragma once

#include "core/Board.h"
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <istream>
#include <string>

namespace neural {
// GMPOL001：推理与 C++ 训练器共用这一份编码与前向，避免两套实现在补零或坐标上悄悄分叉。
class PolicyNet {
public:
    using Clock=std::chrono::steady_clock;
    static constexpr int Cells=BoardConst::SIZE*BoardConst::SIZE;
    static constexpr int Planes=5, Channels=8;
    static constexpr int W1=0, B1=Channels*Planes*5*5, W2=B1+Channels, B2=W2+Channels*Channels*3*3,
                         W3=B2+Channels, B3=W3+Channels, ParamCount=B3+1;
    using Params=std::array<float,ParamCount>;
    using Input=std::array<float,Planes*Cells>;
    using Logits=std::array<float,Cells>;
    struct Activations { std::array<float,Channels*Cells> first, second; };

    bool load(const std::string& path);
    bool load(std::istream& bytes);
    bool infer(const Board& board,Stone side,Logits& logits,
               Clock::time_point deadline,const std::atomic<bool>* cancel=nullptr) const;
    const Params& params() const { return params_; }

    static bool parse(std::istream& bytes,Params& out);
    // 拒绝覆盖已有文件，也拒绝写出 load 不肯接受的权重。
    static bool write(const std::filesystem::path& path,const Params& params);
    // 策略与估值共用 float32 小端布局；魔数不同，防止把一种权重误当另一种加载。
    static bool parseBlob(std::istream& bytes,const char* magic,Params& out);
    static bool writeBlob(const std::filesystem::path& path,const char* magic,const Params& params);
    static bool acceptable(const Params& params);
    static bool encode(const Board& board,Stone side,Input& input);
    static bool forward(const Params& params,const Input& input,Activations& act,Logits& logits,
                        Clock::time_point deadline,const std::atomic<bool>* cancel=nullptr);
private:
    Params params_{};
    bool valid_=false;
};
}
