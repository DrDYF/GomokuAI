// C++ 估值网训练入口：只写新目录，失败返回非零且不留下可用 value.bin。
#include "Sha256.h"
#include "ValueTrainer.h"
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {
int usage(const char* why) {
    if(why) std::cerr<<"neural_value_train: "<<why<<"\n";
    std::cerr<<"用法: neural_value_train --data <dataset-dir> --out <new-dir> [--epochs N] [--seed N]\n"
               "       [--batch-size N] [--lr X] [--val-fraction X] [--threads N] [--init <value.bin>] [--quiet]\n";
    return 2;
}
template<class T>
bool parseInt(std::string_view s,T& out) {
    const auto r=std::from_chars(s.data(),s.data()+s.size(),out);
    return r.ec==std::errc() && r.ptr==s.data()+s.size();
}
bool parseReal(const std::string& s,double& out) {
    char* end=nullptr;
    out=std::strtod(s.c_str(),&end);
    return !s.empty() && end==s.c_str()+s.size() && std::isfinite(out);
}
}

int main(int argc,char** argv) {
    neural::TrainConfig cfg;
    cfg.progress=true;
    cfg.learningRate=0.001;
    bool hasData=false, hasOut=false;
    for(int i=1;i<argc;++i) {
        const std::string key=argv[i];
        if(key=="--quiet") { cfg.progress=false; continue; }
        if(i+1>=argc) return usage("参数缺少取值");
        const std::string val=argv[++i];
        bool ok=true;
        if(key=="--data") { cfg.data=std::filesystem::u8path(val); hasData=true; }
        else if(key=="--out") { cfg.out=std::filesystem::u8path(val); hasOut=true; }
        else if(key=="--init") cfg.init=std::filesystem::u8path(val);
        else if(key=="--epochs") ok=parseInt(val,cfg.epochs);
        else if(key=="--seed") ok=parseInt(val,cfg.seed);
        else if(key=="--batch-size") ok=parseInt(val,cfg.batchSize);
        else if(key=="--threads") ok=parseInt(val,cfg.threads);
        else if(key=="--lr") ok=parseReal(val,cfg.learningRate);
        else if(key=="--val-fraction") ok=parseReal(val,cfg.validationFraction);
        else return usage("未知参数");
        if(!ok) return usage("数值参数非法");
    }
    if(!hasData || !hasOut) return usage("必须给出 --data 与 --out");
    cfg.trainerSha=neural::sha256File(std::filesystem::u8path(argv[0]));
    if(cfg.trainerSha.empty()) cfg.trainerSha=neural::sha256File(std::filesystem::u8path(std::string(argv[0])+".exe"));
    neural::ValueTrainResult result;
    std::string error;
    if(!neural::trainValue(cfg,result,error)) {
        std::cerr<<"neural_value_train: "<<error<<"\n";
        return 1;
    }
    std::cout<<"best epoch="<<result.selectedEpoch<<" val_mse="<<result.selected.mse
             <<" zero_mse="<<result.selected.zeroMse<<" sign="<<result.selected.signAccuracy
             <<" parity_max_abs="<<result.parityMaxAbs<<" value_sha256="<<result.valueSha<<"\n";
    return 0;
}
