#pragma once

#include "Trainer.h"
#include "ValueNet.h"

namespace neural {
// value 一律是"轮到走的一方"视角，范围 [-1,1]；读入时就统一视角，训练与推理不再翻符号。
struct ValueSample {
    std::string family;
    std::vector<Point> history;
    float value=0;
};
struct ValueDataset {
    std::vector<ValueSample> rows;
    std::string datasetSha, samplesSha, kind;
};
// 接受两种目录：gomoku-value-dataset（行内 value 字段）与 katagomo-policy-dataset（取 teacher_white_value 换算）。
bool loadValueDataset(const std::filesystem::path& dir,ValueDataset& out,std::string& error);
bool valueInput(const ValueSample& s,int symmetry,PolicyNet::Input& input);
void initializeValue(std::uint64_t seed,ValueNet::Params& params);
// 平方误差 (tanh(mean)-target)^2；grad 非空时累加梯度。
double valueLossAndGradient(const ValueNet::Params& params,const PolicyNet::Input& input,float target,
                            Gradient* grad,float* predicted=nullptr);

struct ValueMetrics {
    double mse=0, zeroMse=0, signAccuracy=0;
    std::size_t rows=0, families=0, signedRows=0;
};
// 家族内先平均再跨家族平均；signAccuracy 只统计 |target|>=0.2 的行，接近和棋的标签不算胜负方向。
bool evaluateValue(const ValueNet::Params& params,const ValueDataset& data,const std::vector<std::size_t>& rows,
                   ValueMetrics& out,std::string& error);
std::string valueMetricsJson(const ValueMetrics& m);

struct ValueTrainResult {
    int selectedEpoch=0;
    ValueMetrics initial, selected;
    std::string valueSha;
    double parityMaxAbs=0;
    std::size_t parityRows=0;
};
// 复用 TrainConfig；init 指向 value.bin。只写新目录，失败不留下 value.bin。
bool trainValue(const TrainConfig& config,ValueTrainResult& result,std::string& error);
}
