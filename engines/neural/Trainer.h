#pragma once

#include "PolicyNet.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace neural {
using Target=std::array<float,PolicyNet::Cells>;
using Gradient=std::array<double,PolicyNet::ParamCount>;

struct Sample {
    std::string family;
    std::vector<Point> history;
    Target target{};
};
struct Dataset {
    std::vector<Sample> rows;
    std::string datasetSha, samplesSha;
};
// 与 arena.pool.canonical / family_key 同口径：颜色不可交换，着序与离边距离不算新形状。
std::string canonicalKey(const std::vector<Point>& moves);
std::string familyKey(const std::vector<Point>& moves);
bool loadDataset(const std::filesystem::path& dir,Dataset& out,std::string& error);

struct Split {
    std::vector<std::size_t> train, valid;
    std::vector<std::vector<std::string>> trainGroups, validGroups;
};
// 同一盘面出现在不同家族时整组并到一侧，验证集不能靠换着序泄漏训练局面。
bool splitDataset(const Dataset& data,std::uint64_t seed,double fraction,Split& out,std::string& error);
// 策略与估值数据共用的切分：只看每行的家族与棋谱，保证两种网络的防泄漏口径一致。
bool splitRows(const std::vector<const std::string*>& families,const std::vector<const std::vector<Point>*>& histories,
               std::uint64_t seed,double fraction,Split& out,std::string& error);
// 任何非法着、中途已成五或终局都拒绝。
bool replay(const std::vector<Point>& moves,Board& board);

// 标准库分布的输出因实现而异；固定算法才能保证同一 seed 在不同编译器上得到同一权重。
class Rng {
public:
    explicit Rng(std::uint64_t seed) : g_(seed) {}
    std::uint64_t below(std::uint64_t n);
    double uniform();
    double normal();
private:
    std::mt19937_64 g_;
    bool spare_=false;
    double cached_=0;
};

Point transformPoint(Point p,int symmetry);
// 按 D4 对称同时变换棋谱与目标分布后重新编码，最后一手平面随之移动。
bool sampleInput(const Sample& s,int symmetry,PolicyNet::Input& input,Target& target);
void initialize(std::uint64_t seed,PolicyNet::Params& params);
// 软目标交叉熵，只在空点上做 softmax；grad 非空时累加（不清零）该样本的梯度。
double lossAndGradient(const PolicyNet::Params& params,const PolicyNet::Input& input,const Target& target,
                       Gradient* grad,std::array<double,PolicyNet::Cells>* prob=nullptr);
// 从每格输出的梯度反传到全部参数（累加）；估值网与策略网共用同一主干，梯度只写一份。
void backprop(const PolicyNet::Params& params,const PolicyNet::Input& input,const PolicyNet::Activations& act,
              const std::array<double,PolicyNet::Cells>& dz,Gradient& grad);

struct Metrics {
    double crossEntropy=0, klTeacherStudent=0, teacherTop1=0, teacherTop3=0, uniformLegalCrossEntropy=0;
    std::size_t rows=0, families=0;
};
// 先在家族内平均再跨家族平均，避免长家族主导验证分数。
bool evaluate(const PolicyNet::Params& params,const Dataset& data,const std::vector<std::size_t>& rows,
              Metrics& out,std::string& error);
std::string metricsJson(const Metrics& m);

struct TrainConfig {
    std::filesystem::path data, out, init;
    int epochs=12, batchSize=16, threads=1;
    std::uint64_t seed=1;
    double learningRate=0.002, validationFraction=0.2;
    std::string trainerSha;
    bool progress=false;
};
struct TrainResult {
    int selectedEpoch=0;
    Metrics initial, selected;
    std::string policySha;
    double parityMaxAbs=0;
    std::size_t parityRows=0;
};
// 只写入新建目录；任何校验失败都不留下可被误用的 policy.bin。
bool train(const TrainConfig& config,TrainResult& result,std::string& error);
}
