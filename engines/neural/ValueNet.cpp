#include "ValueNet.h"
#include <cmath>
#include <fstream>

namespace neural {
bool ValueNet::load(const std::string& path) {
    std::ifstream file(path,std::ios::binary);
    return load(file);
}

bool ValueNet::load(std::istream& bytes) {
    valid_=false;
    Params loaded;
    if(!parse(bytes,loaded)) return false;
    params_=loaded;
    valid_=true;
    return true;
}

bool ValueNet::parse(std::istream& bytes,Params& out) { return PolicyNet::parseBlob(bytes,Magic,out); }

bool ValueNet::write(const std::filesystem::path& path,const Params& params) {
    return PolicyNet::writeBlob(path,Magic,params);
}

bool ValueNet::forward(const Params& params,const PolicyNet::Input& input,PolicyNet::Activations& act,
                       double& mean,float& value,Clock::time_point deadline,const std::atomic<bool>* cancel) {
    PolicyNet::Logits z;
    if(!PolicyNet::forward(params,input,act,z,deadline,cancel)) return false;
    double sum=0;
    for(float v:z) sum+=v;
    mean=sum/double(PolicyNet::Cells);
    value=float(std::tanh(mean));
    return std::isfinite(mean) && std::isfinite(value);
}

bool ValueNet::evaluate(const Board& board,Stone side,float& value,
                        Clock::time_point deadline,const std::atomic<bool>* cancel) const {
    if(!valid_) return false;
    PolicyNet::Input input;
    if(!PolicyNet::encode(board,side,input)) return false;
    PolicyNet::Activations act;
    double mean=0;
    float v=0;
    if(!forward(params_,input,act,mean,v,deadline,cancel)) return false;
    value=v;
    return true;
}
}
