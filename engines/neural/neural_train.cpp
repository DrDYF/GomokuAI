// C++ 策略网训练入口：只写新目录，任何失败返回非零且不留下可用 policy.bin。
#include "Sha256.h"
#include "Trainer.h"
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {
int usage(const char* why) {
    if(why) std::cerr<<"neural_train: "<<why<<"\n";
    std::cerr<<"用法: neural_train --data <dataset-dir> --out <new-dir> [--epochs N] [--seed N]\n"
               "       [--batch-size N] [--lr X] [--val-fraction X] [--threads N] [--init <policy.bin>] [--quiet]\n";
    return 2;
}

template<class T>
bool parseInt(std::string_view s,T& out) {
    const auto r=std::from_chars(s.data(),s.data()+s.size(),out);
    return r.ec==std::errc() && r.ptr==s.data()+s.size();
}

bool parseReal(const std::string& s,double& out) {
    // 只接受完整、有限的十进制数，避免 "0.1abc" 被静默截断。
    char* end=nullptr;
    out=std::strtod(s.c_str(),&end);
    return !s.empty() && end==s.c_str()+s.size() && std::isfinite(out);
}
}

int main(int argc,char** argv) {
    neural::TrainConfig cfg;
    cfg.progress=true;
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
    // 报告锁定训练器二进制指纹，复现时可核对是否同一份程序。
    cfg.trainerSha=neural::sha256File(std::filesystem::u8path(argv[0]));
    if(cfg.trainerSha.empty()) cfg.trainerSha=neural::sha256File(std::filesystem::u8path(std::string(argv[0])+".exe"));
    neural::TrainResult result;
    std::string error;
    if(!neural::train(cfg,result,error)) {
        std::cerr<<"neural_train: "<<error<<"\n";
        return 1;
    }
    std::cout<<"best epoch="<<result.selectedEpoch<<" val_ce="<<result.selected.crossEntropy
             <<" top1="<<result.selected.teacherTop1<<" top3="<<result.selected.teacherTop3
             <<" parity_max_abs="<<result.parityMaxAbs<<" policy_sha256="<<result.policySha<<"\n";
    return 0;
}
