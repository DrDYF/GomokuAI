#include "ValueTrainer.h"
#include "Json.h"
#include "Sha256.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <thread>

namespace neural {
namespace {
constexpr int Cells=PolicyNet::Cells;
using Clock=PolicyNet::Clock;

bool readText(const std::filesystem::path& path,std::string& out) {
    std::ifstream in(path,std::ios::binary);
    if(!in) return false;
    std::ostringstream ss;
    ss<<in.rdbuf();
    out=ss.str();
    return !in.bad();
}

bool writeFresh(const std::filesystem::path& path,const std::string& text) {
    std::error_code ec;
    if(std::filesystem::exists(path,ec) || ec) return false;
    std::ofstream out(path,std::ios::binary);
    out<<text;
    out.close();
    return static_cast<bool>(out);
}
}

bool loadValueDataset(const std::filesystem::path& dir,ValueDataset& out,std::string& error) {
    std::string manifest, samples;
    if(!readText(dir/"dataset.json",manifest) || !readText(dir/"samples.jsonl",samples)) {
        error="无法读取 dataset.json 或 samples.jsonl";
        return false;
    }
    json::Value info;
    if(!json::parse(manifest,info,error)) { error="dataset.json: "+error; return false; }
    const auto* schema=info.get("schema");
    const auto* kind=info.get("kind");
    const auto* count=info.get("count");
    const auto* digest=info.get("samples_sha256");
    if(!schema || !schema->isInt() || schema->number!=1 || !kind || kind->type!=json::Value::Type::String ||
       (kind->text!="gomoku-value-dataset" && kind->text!="katagomo-policy-dataset")) {
        error="不支持的数据集版本或用途";
        return false;
    }
    ValueDataset data;
    data.kind=kind->text;
    data.datasetSha=sha256Hex(manifest);
    data.samplesSha=sha256Hex(samples);
    if(!count || !count->isInt() || !digest || digest->type!=json::Value::Type::String || digest->text!=data.samplesSha) {
        error="数据集数量字段或 samples_sha256 不符";
        return false;
    }
    const bool teacher=data.kind=="katagomo-policy-dataset";
    std::size_t start=0, line=0;
    while(start<samples.size()) {
        std::size_t end=samples.find('\n',start);
        if(end==std::string::npos) end=samples.size();
        const std::string_view text(samples.data()+start,end-start);
        start=end+1;
        ++line;
        const std::string where="第 "+std::to_string(line)+" 行";
        json::Value row;
        if(!json::parse(text,row,error)) { error=where+": "+error; return false; }
        const auto* history=row.get("history");
        const auto* family=row.get("family");
        const auto* value=row.get(teacher ? "teacher_white_value" : "value");
        if(!history || history->type!=json::Value::Type::Array || !family || family->type!=json::Value::Type::String ||
           !value || value->type!=json::Value::Type::Number || !std::isfinite(value->number) ||
           value->number<-1 || value->number>1) {
            error=where+"缺少 history/family 或估值标签非法";
            return false;
        }
        ValueSample s;
        for(const auto& mv:history->items) {
            if(mv.type!=json::Value::Type::Array || mv.items.size()!=2 || !mv.items[0].isInt() || !mv.items[1].isInt()) {
                error=where+"着法格式非法";
                return false;
            }
            s.history.emplace_back(int(mv.items[0].number),int(mv.items[1].number));
        }
        Board board;
        if(s.history.size()<3 || !replay(s.history,board) || family->text!=familyKey(s.history)) {
            error=where+"棋盘或家族非法";
            return false;
        }
        const Stone side=board.getCurrentPlayer();
        if(const auto* tag=row.get("side")) {
            if(tag->type!=json::Value::Type::String || tag->text!=(side==Stone::Black ? "black" : "white")) {
                error=where+"行动方标签不符";
                return false;
            }
        }
        // 教师给的是白方视角；黑方行动时取反，换成行动方视角。
        s.value=float(teacher && side==Stone::Black ? -value->number : value->number);
        s.family=family->text;
        data.rows.push_back(std::move(s));
    }
    if(data.rows.empty() || data.rows.size()!=std::size_t(count->number)) {
        error="数据集为空或 count 与行数不符";
        return false;
    }
    out=std::move(data);
    return true;
}

bool valueInput(const ValueSample& s,int symmetry,PolicyNet::Input& input) {
    std::vector<Point> moves;
    moves.reserve(s.history.size());
    for(Point p:s.history) moves.push_back(transformPoint(p,symmetry));
    Board board;
    return replay(moves,board) && PolicyNet::encode(board,board.getCurrentPlayer(),input);
}

void initializeValue(std::uint64_t seed,ValueNet::Params& params) {
    initialize(seed,params);
    // 输出层缩小，初始 tanh 远离饱和区，否则梯度一开始就接近零。
    for(int k=PolicyNet::W3;k<PolicyNet::B3;++k) params[k]*=0.1f;
}

double valueLossAndGradient(const ValueNet::Params& params,const PolicyNet::Input& input,float target,
                            Gradient* grad,float* predicted) {
    PolicyNet::Activations act;
    double mean=0;
    float v=0;
    if(!ValueNet::forward(params,input,act,mean,v,Clock::time_point::max())) return std::numeric_limits<double>::quiet_NaN();
    const double diff=double(v)-double(target);
    if(predicted) *predicted=v;
    if(grad) {
        // 全盘平均对每格的偏导都是 1/225；已落子格同样计入，与推理端的平均口径一致。
        const double dm=2*diff*(1-double(v)*double(v))/double(Cells);
        std::array<double,Cells> dz;
        dz.fill(dm);
        backprop(params,input,act,dz,*grad);
    }
    return diff*diff;
}

bool evaluateValue(const ValueNet::Params& params,const ValueDataset& data,const std::vector<std::size_t>& rows,
                   ValueMetrics& out,std::string& error) {
    if(rows.empty()) { error="评估集为空"; return false; }
    struct Acc { double mse=0, zero=0, hit=0; std::size_t n=0, signedN=0; };
    std::map<std::string,Acc> groups;
    std::size_t signedRows=0;
    for(std::size_t r:rows) {
        if(r>=data.rows.size()) { error="评估行号越界"; return false; }
        const auto& s=data.rows[r];
        PolicyNet::Input input;
        if(!valueInput(s,0,input)) { error="评估样本无法编码"; return false; }
        float v=0;
        const double loss=valueLossAndGradient(params,input,s.value,nullptr,&v);
        if(!std::isfinite(loss)) { error="评估出现非有限损失"; return false; }
        auto& g=groups[s.family];
        g.mse+=loss;
        g.zero+=double(s.value)*double(s.value);
        ++g.n;
        if(std::abs(s.value)>=0.2f) {
            ++g.signedN; ++signedRows;
            if((v>0)==(s.value>0)) g.hit+=1;
        }
    }
    ValueMetrics m;
    std::size_t signedFamilies=0;
    for(const auto& [_,g]:groups) {
        m.mse+=g.mse/double(g.n);
        m.zeroMse+=g.zero/double(g.n);
        if(g.signedN) { m.signAccuracy+=g.hit/double(g.signedN); ++signedFamilies; }
    }
    m.mse/=double(groups.size());
    m.zeroMse/=double(groups.size());
    m.signAccuracy=signedFamilies ? m.signAccuracy/double(signedFamilies) : 0;
    m.rows=rows.size(); m.families=groups.size(); m.signedRows=signedRows;
    out=m;
    return true;
}

std::string valueMetricsJson(const ValueMetrics& m) {
    return "{\"mse\": "+json::number(m.mse)+", \"zero_predictor_mse\": "+json::number(m.zeroMse)+
        ", \"sign_accuracy\": "+json::number(m.signAccuracy)+", \"rows\": "+std::to_string(m.rows)+
        ", \"families\": "+std::to_string(m.families)+", \"signed_rows\": "+std::to_string(m.signedRows)+"}";
}

namespace {
// 每样本独立求梯度后按样本序合并，线程数不改变结果。
bool valueBatch(const ValueNet::Params& params,const std::vector<PolicyNet::Input>& xs,const std::vector<float>& ys,
                int threads,Gradient& total,double& lossSum) {
    const std::size_t n=xs.size();
    const std::size_t parts=std::max<std::size_t>(1,std::min<std::size_t>(std::size_t(threads),n));
    std::vector<Gradient> grads(n);
    std::vector<double> losses(n,0);
    auto work=[&](std::size_t part) {
        for(std::size_t i=part;i<n;i+=parts) {
            grads[i].fill(0);
            losses[i]=valueLossAndGradient(params,xs[i],ys[i],&grads[i]);
        }
    };
    if(parts==1) work(0);
    else {
        std::vector<std::thread> pool;
        for(std::size_t p=1;p<parts;++p) pool.emplace_back(work,p);
        work(0);
        for(auto& t:pool) t.join();
    }
    total.fill(0);
    for(const auto& g:grads) for(int k=0;k<PolicyNet::ParamCount;++k) total[k]+=g[k];
    for(double& v:total) { v/=double(n); if(!std::isfinite(v)) return false; }
    for(double l:losses) { if(!std::isfinite(l)) return false; lossSum+=l; }
    return true;
}
}

bool trainValue(const TrainConfig& config,ValueTrainResult& result,std::string& error) {
    if(config.epochs<1 || config.batchSize<1 || config.threads<1 || config.threads>64 ||
       !(config.learningRate>0 && config.learningRate<=1) ||
       !(config.validationFraction>0 && config.validationFraction<1)) {
        error="非法训练参数";
        return false;
    }
    std::error_code ec;
    if(std::filesystem::exists(config.out,ec) || ec) { error="输出目录已存在："+config.out.string(); return false; }
    ValueDataset data;
    if(!loadValueDataset(config.data,data,error)) return false;
    std::vector<const std::string*> families;
    std::vector<const std::vector<Point>*> histories;
    for(const auto& s:data.rows) { families.push_back(&s.family); histories.push_back(&s.history); }
    Split split;
    if(!splitRows(families,histories,config.seed,config.validationFraction,split,error)) return false;
    if(split.train.empty() || split.valid.empty()) { error="训练集或验证集为空"; return false; }
    ValueNet::Params w;
    std::string initSha;
    if(config.init.empty()) initializeValue(config.seed,w);
    else {
        std::ifstream in(config.init,std::ios::binary);
        if(!ValueNet::parse(in,w)) { error="初始权重无法加载："+config.init.string(); return false; }
        initSha=sha256File(config.init);
    }
    ValueMetrics initial;
    if(!evaluateValue(w,data,split.valid,initial,error)) return false;
    std::vector<double> m(PolicyNet::ParamCount,0), v(PolicyNet::ParamCount,0);
    Rng rng(config.seed*0x9e3779b97f4a7c15ULL+7);
    long long step=0;
    int bestEpoch=0;
    double bestMse=std::numeric_limits<double>::infinity();
    ValueNet::Params best{};
    ValueMetrics selected;
    std::vector<std::string> curve;
    std::vector<std::size_t> order=split.train;
    for(int epoch=1;epoch<=config.epochs;++epoch) {
        for(std::size_t i=order.size();i>1;--i) std::swap(order[i-1],order[rng.below(i)]);
        double lossSum=0;
        for(std::size_t start=0;start<order.size();start+=std::size_t(config.batchSize)) {
            const std::size_t end=std::min(order.size(),start+std::size_t(config.batchSize));
            std::vector<PolicyNet::Input> xs(end-start);
            std::vector<float> ys(end-start);
            for(std::size_t i=start;i<end;++i) {
                const auto& s=data.rows[order[i]];
                if(!valueInput(s,int(rng.below(8)),xs[i-start])) { error="训练样本无法编码"; return false; }
                ys[i-start]=s.value;
            }
            Gradient g;
            if(!valueBatch(w,xs,ys,config.threads,g,lossSum)) { error="非有限梯度或损失，未导出候选权重"; return false; }
            ++step;
            const double c1=1-std::pow(0.9,double(step)), c2=1-std::pow(0.999,double(step));
            for(int k=0;k<PolicyNet::ParamCount;++k) {
                m[k]=0.9*m[k]+0.1*g[k];
                v[k]=0.999*v[k]+0.001*g[k]*g[k];
                const double next=double(w[k])-config.learningRate*(m[k]/c1)/(std::sqrt(v[k]/c2)+1e-8);
                if(!std::isfinite(next)) { error="参数更新非有限"; return false; }
                w[k]=float(next);
            }
        }
        ValueMetrics measured;
        if(!evaluateValue(w,data,split.valid,measured,error)) return false;
        const double trainMse=lossSum/double(order.size());
        curve.push_back("{\"epoch\": "+std::to_string(epoch)+", \"augmented_training_mse\": "+json::number(trainMse)+
                        ", \"validation_family_mean\": "+valueMetricsJson(measured)+"}");
        if(measured.mse<bestMse && PolicyNet::acceptable(w)) {
            bestMse=measured.mse; bestEpoch=epoch; best=w; selected=measured;
        }
        if(config.progress)
            std::cerr<<"epoch "<<epoch<<": train_mse="<<trainMse<<" val_mse="<<measured.mse
                     <<" sign="<<measured.signAccuracy<<std::endl;
    }
    if(!bestEpoch) { error="没有可导出的有限验证结果"; return false; }
    if(!std::filesystem::create_directories(config.out,ec) || ec) { error="无法新建输出目录"; return false; }
    const auto valuePath=config.out/"value.bin";
    if(!ValueNet::write(valuePath,best)) { error="value.bin 写出失败"; return false; }
    // 回读后走推理端路径（Board → encode → forward），与训练端前向逐行对照。
    double parity=0;
    std::size_t parityRows=0;
    {
        ValueNet net;
        bool ok=net.load(valuePath.string());
        for(std::size_t i=0;ok && i<split.valid.size() && parityRows<32;++i,++parityRows) {
            const auto& s=data.rows[split.valid[i]];
            Board board;
            PolicyNet::Input input;
            PolicyNet::Activations act;
            double mean=0;
            float a=0, b=0;
            ok=replay(s.history,board) && valueInput(s,0,input) &&
               ValueNet::forward(best,input,act,mean,a,Clock::time_point::max()) &&
               net.evaluate(board,board.getCurrentPlayer(),b,Clock::time_point::max());
            if(ok) parity=std::max(parity,double(std::abs(a-b)));
        }
        if(!ok || parity>1e-6) {
            std::filesystem::remove(valuePath,ec);
            error="导出权重回读校验失败，已删除 value.bin";
            return false;
        }
    }
    auto groups=[](const std::vector<std::vector<std::string>>& g) {
        std::string out="[";
        for(std::size_t i=0;i<g.size();++i) {
            out+=i ? ", [" : "[";
            for(std::size_t j=0;j<g[i].size();++j) out+=(j ? ", " : "")+json::quote(g[i][j]);
            out+="]";
        }
        return out+"]";
    };
    const std::string splitText="{\n  \"validation_groups\": "+groups(split.validGroups)+
        ",\n  \"training_groups\": "+groups(split.trainGroups)+
        ",\n  \"training_rows\": "+std::to_string(split.train.size())+
        ",\n  \"validation_rows\": "+std::to_string(split.valid.size())+"\n}\n";
    const auto splitPath=config.out/"split.json";
    if(!writeFresh(splitPath,splitText)) { std::filesystem::remove(valuePath,ec); error="split.json 写出失败"; return false; }
    std::string epochs="[";
    for(std::size_t i=0;i<curve.size();++i) epochs+=(i ? ",\n    " : "\n    ")+curve[i];
    epochs+="\n  ]";
    const std::string valueSha=sha256File(valuePath);
    const std::string report="{\n  \"schema\": 1,\n  \"kind\": \"neural-value-training\",\n  \"format\": \"GMVAL001\""
        ",\n  \"data\": "+json::quote(std::filesystem::absolute(config.data).u8string())+
        ",\n  \"data_kind\": "+json::quote(data.kind)+
        ",\n  \"dataset_sha256\": "+json::quote(data.datasetSha)+
        ",\n  \"samples_sha256\": "+json::quote(data.samplesSha)+
        ",\n  \"split_sha256\": "+json::quote(sha256File(splitPath))+
        ",\n  \"seed\": "+std::to_string(config.seed)+
        ",\n  \"epochs\": "+std::to_string(config.epochs)+
        ",\n  \"batch_size\": "+std::to_string(config.batchSize)+
        ",\n  \"threads\": "+std::to_string(config.threads)+
        ",\n  \"learning_rate\": "+json::number(config.learningRate)+
        ",\n  \"validation_fraction\": "+json::number(config.validationFraction)+
        ",\n  \"init_sha256\": "+(initSha.empty() ? std::string("null") : json::quote(initSha))+
        ",\n  \"loss\": \"MSE on tanh, side-to-move perspective\",\n  \"optimizer\": \"Adam\",\n  \"device\": \"C++ CPU\""
        ",\n  \"initial_validation_family_mean\": "+valueMetricsJson(initial)+
        ",\n  \"epochs_log\": "+epochs+
        ",\n  \"selected_epoch\": "+std::to_string(bestEpoch)+
        ",\n  \"selected_validation_family_mean\": "+valueMetricsJson(selected)+
        ",\n  \"value_sha256\": "+json::quote(valueSha)+
        ",\n  \"parity_max_abs\": "+json::number(parity)+
        ",\n  \"parity_rows\": "+std::to_string(parityRows)+
        ",\n  \"trainer_sha256\": "+(config.trainerSha.empty() ? std::string("null") : json::quote(config.trainerSha))+
        ",\n  \"limitation\": \"验证 MSE 只说明拟合标签；必须用同二进制 value-on/off 对局证明棋力。\"\n}\n";
    if(valueSha.empty() || !writeFresh(config.out/"value-training.json",report)) {
        std::filesystem::remove(valuePath,ec);
        error="value-training.json 写出失败，已删除 value.bin";
        return false;
    }
    result.selectedEpoch=bestEpoch;
    result.initial=initial;
    result.selected=selected;
    result.valueSha=valueSha;
    result.parityMaxAbs=parity;
    result.parityRows=parityRows;
    return true;
}
}
