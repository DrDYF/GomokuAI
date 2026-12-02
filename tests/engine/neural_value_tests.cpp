// 估值网自检：梯度、格式隔离、视角换算、搜索回退等价与训练复现，都必须不靠 Python 验证。
#include "Json.h"
#include "Sha256.h"
#include "ValueTrainer.h"
#include "IncrementalValue.h"
#include "ai/AIEngine.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace {
using namespace neural;
namespace fs=std::filesystem;
using Net=PolicyNet;

void require(bool ok,const std::string& msg) { if(!ok) throw std::runtime_error(msg); }

Board play(const std::vector<Point>& moves) {
    Board b;
    for(Point p:moves) require(b.place(p,b.getCurrentPlayer()),"测试棋谱非法");
    return b;
}

void gradients() {
    ValueSample s;
    s.history={{7,7},{8,8},{7,8},{9,9},{7,9}};
    s.value=0.7f;
    Net::Input input;
    require(valueInput(s,0,input),"编码失败");
    ValueNet::Params p;
    initializeValue(11,p);
    for(int o=0;o<8;++o) { p[Net::B1+o]=0.05f; p[Net::B2+o]=0.05f; }
    for(int k=Net::W3;k<Net::B3;++k) p[k]*=5;
    Gradient g{};
    const double base=valueLossAndGradient(p,input,s.value,&g);
    require(std::isfinite(base) && base>0,"损失非有限或为零");
    auto pattern=[&](const ValueNet::Params& q) {
        Net::Activations act; double mean; float v;
        require(ValueNet::forward(q,input,act,mean,v,Net::Clock::time_point::max()),"前向失败");
        std::vector<bool> on;
        for(float x:act.first) on.push_back(x>0);
        for(float x:act.second) on.push_back(x>0);
        return on;
    };
    const auto basePattern=pattern(p);
    const int blocks[7]={Net::W1,Net::B1,Net::W2,Net::B2,Net::W3,Net::B3,Net::ParamCount};
    int checked=0;
    for(int b=0;b<6;++b) {
        int best=-1;
        for(int k=blocks[b];k<blocks[b+1];++k) if(best<0 || std::abs(g[k])>std::abs(g[best])) best=k;
        for(float eps:{1e-2f,3e-3f,1e-3f}) {
            ValueNet::Params hi=p, lo=p;
            hi[best]+=eps; lo[best]-=eps;
            if(pattern(hi)!=basePattern || pattern(lo)!=basePattern) continue;
            const double num=(valueLossAndGradient(hi,input,s.value,nullptr)-valueLossAndGradient(lo,input,s.value,nullptr))/
                             (double(hi[best])-double(lo[best]));
            require(std::abs(num-g[best])<=1e-4+2e-2*std::abs(g[best]),
                    "梯度不符 k="+std::to_string(best)+" num="+std::to_string(num)+" ana="+std::to_string(g[best]));
            ++checked;
            break;
        }
    }
    require(checked>=4,"可检梯度过少："+std::to_string(checked));
    ValueNet::Params q=p;
    for(int k=0;k<Net::ParamCount;++k) q[k]=float(p[k]-1e-2*g[k]);
    require(valueLossAndGradient(q,input,s.value,nullptr)<base,"负梯度方向损失未下降");
}

void formats(const fs::path& root) {
    ValueNet::Params p;
    initializeValue(3,p);
    fs::create_directories(root);
    require(ValueNet::write(root/"v.bin",p) && Net::write(root/"p.bin",p),"写出失败");
    require(!ValueNet::write(root/"v.bin",p),"覆盖已有文件未拒绝");
    ValueNet v; Net pol;
    require(v.load((root/"v.bin").string()) && pol.load((root/"p.bin").string()),"合法权重被拒");
    require(!v.load((root/"p.bin").string()) && !v.loaded(),"策略权重被当作估值网加载");
    require(!pol.load((root/"v.bin").string()),"估值权重被当作策略网加载");
    std::string blob(ValueNet::Magic,8);
    for(float x:p) { char b[4]; std::memcpy(b,&x,4); blob.append(b,4); }
    auto accepts=[](const std::string& bytes) { std::istringstream in(bytes); ValueNet::Params q; return ValueNet::parse(in,q); };
    require(accepts(blob),"字节流被拒");
    require(!accepts(blob.substr(0,blob.size()-1)) && !accepts(blob+'x'),"截断或尾随未拒绝");
    std::string nan=blob;
    const float qn=std::numeric_limits<float>::quiet_NaN();
    std::memcpy(&nan[8+4*20],&qn,4);
    require(!accepts(nan),"NaN 未拒绝");
    float out=0;
    require(v.load((root/"v.bin").string()) && v.evaluate(play({{7,7},{8,8},{7,8}}),Stone::White,out,
            ValueNet::Clock::time_point::max()) && out>-1 && out<1,"推理失败或越界");
    require(!v.evaluate(play({{7,7},{8,8},{7,8}}),Stone::Black,out,ValueNet::Clock::time_point::max()),"行动方不符未拒绝");
}

void incremental(const fs::path& root) {
    ValueNet net;
    require(net.load((root/"fmt/v.bin").string()),"缺少测试权重");
    IncrementalValue cached(net);
    auto compare=[&](const Board& b) {
        float a=0,z=0;
        const auto side=b.getCurrentPlayer();
        require(net.evaluate(b,side,a,ValueNet::Clock::time_point::max()) && cached.evaluate(b,side,z),"推理失败");
        require(std::abs(a-z)<=1e-6f,"增量与整盘输出不符："+std::to_string(a)+" / "+
                std::to_string(z)+" 手数 "+std::to_string(b.getHistory().size()));
    };
    Rng rng(49);
    Board b;
    for(int i=0;i<1400;++i) {
        if(i%37==0) b.reset();
        if(i%5==0) { b.undo(); b.undo(); }
        if(b.checkWin()!=Stone::Empty) b.undo();
        compare(b);
        Point p(int(rng.below(15)),int(rng.below(15)));
        b.place(p,b.getCurrentPlayer());
        if(i%3==0 && b.checkWin()==Stone::Empty) compare(b);
    }
    const auto a=play({{0,0},{14,14},{2,2},{4,6}});
    const auto z=play({{2,2},{4,6},{0,0},{14,14}});
    compare(a); compare(z); compare(a);
    float v=0;
    require(!cached.evaluate(a,Stone::White,v),"错误视角应拒绝");
    require(!cached.evaluate(play({{0,0},{0,1},{1,0},{2,1},{2,0},{4,1},{3,0},{6,1},{4,0}}),Stone::White,v),
            "终局应拒绝");
}

int datasetParity(const char* model,const char* dataset) {
    ValueNet net;
    ValueDataset data;
    std::string error;
    if(!net.load(model) || !loadValueDataset(dataset,data,error)) throw std::runtime_error("无法读取模型或数据："+error);
    IncrementalValue inc(net);
    float worst=0;
    for(const auto& row:data.rows) {
        Board b;
        if(!replay(row.history,b)) throw std::runtime_error("样本无法重放");
        float a,z;
        if(!inc.evaluate(b,b.getCurrentPlayer(),a) ||
           !net.evaluate(b,b.getCurrentPlayer(),z,ValueNet::Clock::time_point::max()))
            throw std::runtime_error("有效局面推理失败");
        worst=std::max(worst,std::abs(a-z));
    }
    std::cout<<"rows="<<data.rows.size()<<" max_abs="<<worst<<"\n";
    return worst<=1e-6f ? 0 : 1;
}
std::string historyJson(const std::vector<Point>& moves) {
    std::string out="[";
    for(std::size_t i=0;i<moves.size();++i)
        out+=(i ? ",[" : "[")+std::to_string(moves[i].x)+","+std::to_string(moves[i].y)+"]";
    return out+"]";
}

fs::path writeData(const fs::path& dir,const char* kind,const char* field,bool whiteView) {
    const std::vector<std::vector<Point>> games{
        {{7,7},{8,8},{7,8},{9,9},{7,9}},
        {{7,7},{6,6},{8,7},{6,7},{9,8},{5,5}},
        {{3,3},{4,4},{3,5},{5,3},{2,6},{6,2}},
        {{11,4},{10,5},{12,6},{9,4},{11,7},{13,3}},
        {{2,11},{4,12},{3,9},{5,10},{1,13},{6,8}},
        {{12,12},{11,10},{10,12},{13,11},{9,13},{12,9}},
    };
    fs::create_directories(dir);
    std::string rows;
    int count=0;
    for(std::size_t g=0;g<games.size();++g) for(std::size_t len=3;len<=games[g].size();++len) {
        const std::vector<Point> h(games[g].begin(),games[g].begin()+len);
        const bool black=len%2==0;
        // 行动方视角的真值：偶数局黑优、奇数局白优，按长度略有变化，避免标签全同。
        const double mover=(g%2==0 ? 1 : -1)*(black ? 1 : -1)*(0.3+0.1*double(len%3));
        const double stored=whiteView ? (black ? -mover : mover) : mover;
        rows+="{\"history\": "+historyJson(h)+", \"family\": "+json::quote(familyKey(h))+
              ", \"side\": \""+(black ? "black" : "white")+"\", \""+field+"\": "+json::number(stored)+"}\n";
        ++count;
    }
    std::ofstream(dir/"samples.jsonl",std::ios::binary)<<rows;
    std::ofstream(dir/"dataset.json",std::ios::binary)<<"{\"schema\": 1, \"kind\": \""<<kind<<"\", \"count\": "<<count
        <<", \"samples_sha256\": \""<<sha256Hex(rows)<<"\"}\n";
    return dir;
}

void perspective(const fs::path& root) {
    ValueDataset own, teacher;
    std::string e;
    require(loadValueDataset(writeData(root/"own","gomoku-value-dataset","value",false),own,e),"自有数据加载失败："+e);
    require(loadValueDataset(writeData(root/"teacher","katagomo-policy-dataset","teacher_white_value",true),teacher,e),
            "教师数据加载失败："+e);
    require(own.rows.size()==teacher.rows.size(),"两种数据行数不同");
    for(std::size_t i=0;i<own.rows.size();++i)
        require(std::abs(own.rows[i].value-teacher.rows[i].value)<1e-6,"白方视角未换算为行动方视角");
}

struct Constant final : LeafValue {
    float v=0;
    bool ok=true;
    mutable long long calls=0;
    bool value(const Board&,Stone,float& out) const override { ++calls; out=v; return ok; }
};
// 黑方总是好：用来确认网络分确实进入叶节点且视角正确。
struct BlackGood final : LeafValue {
    bool value(const Board&,Stone side,float& out) const override { out=side==Stone::Black ? 1.f : -1.f; return true; }
};

void search() {
    const Board quiet=play({{7,7},{8,7},{6,6},{8,8}});
    SearchOptions o;
    o.maxDepth=3; o.vcf=false;
    auto run=[&](const SearchOptions& opt) {
        auto engine=std::make_unique<AIEngine>();
        return engine->think(quiet,20000,nullptr,opt);
    };
    const auto base=run(o);
    require(base.status==SearchStatus::Move && base.depth==3,"基线搜索未完成");
    auto same=[&](const SearchResult& r,const char* why) {
        require(r.move==base.move && r.score==base.score && r.nodes==base.nodes && r.depth==base.depth,why);
    };
    Constant c;
    o.leafValue=&c; o.valueScale=0;
    same(run(o),"scale=0 改变了搜索");
    require(c.calls==0,"scale=0 仍调用网络");
    o.valueScale=5000;
    const auto zero=run(o);
    same(zero,"恒零网络改变了搜索");
    require(c.calls>0 && zero.valueCalls>0,"网络未被调用");
    c.ok=false; c.v=0.9f;
    const auto failed=run(o);
    same(failed,"推理失败时未回退经典分");
    require(failed.valueFailures>0,"失败未计数");
    // 网络调用一次后应命中缓存：同一棵树里重复叶节点不能重复推理。
    c.ok=true; c.v=0;
    const auto cached=run(o);
    require(cached.valueCacheHits>0,"估值缓存从未命中");
    o.valueMaxPly=0;
    c.calls=0;
    same(run(o),"valueMaxPly=0 改变了搜索");
    require(c.calls==0,"valueMaxPly=0 仍调用网络");
    // 极大权重的"黑方总好"：白方走时根分必然显著低于基线。
    BlackGood bg;
    o.leafValue=&bg; o.valueMaxPly=64; o.valueScale=1000000;
    const Board whiteToMove=play({{7,7},{8,7},{6,6}});
    SearchOptions plain=o; plain.leafValue=nullptr; plain.valueScale=0;
    auto engineA=std::make_unique<AIEngine>(), engineB=std::make_unique<AIEngine>();
    const auto biased=engineA->think(whiteToMove,20000,nullptr,o);
    const auto classic=engineB->think(whiteToMove,20000,nullptr,plain);
    require(biased.score<=classic.score-900000,"网络分符号或视角错误");
}

void training(const fs::path& root) {
    const fs::path data=root/"own";
    auto run=[&](const char* name,int threads) {
        TrainConfig c;
        c.data=data; c.out=root/name; c.epochs=4; c.seed=9; c.batchSize=4; c.threads=threads; c.learningRate=0.003;
        ValueTrainResult r;
        std::string e;
        require(trainValue(c,r,e),std::string("训练失败：")+e);
        require(r.selected.mse<=r.initial.mse+1e-12,"选中权重验证 MSE 高于初始");
        require(r.parityRows>0 && r.parityMaxAbs<=1e-6,"导出回读奇偶校验");
        for(const char* f:{"value.bin","split.json","value-training.json"}) require(fs::exists(c.out/f),"缺少产物");
        json::Value report;
        std::ifstream in(c.out/"value-training.json",std::ios::binary);
        std::ostringstream ss; ss<<in.rdbuf();
        require(json::parse(ss.str(),report,e) && report.get("value_sha256") &&
                report.get("value_sha256")->text==r.valueSha,"value-training.json 不合法");
        return r.valueSha;
    };
    const auto a=run("va",1), b=run("vb",1), c=run("vc",3);
    require(a==b,"同 seed 两次训练权重不同");
    require(a==c,"线程数改变了训练结果");
    TrainConfig again;
    again.data=data; again.out=root/"va";
    ValueTrainResult r;
    std::string e;
    require(!trainValue(again,r,e),"覆盖已有输出目录未被拒绝");
}
}

int main(int argc,char** argv) {
    const fs::path root=fs::temp_directory_path()/("gomoku-neural-value-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        if(argc!=1) return argc==4 && std::string(argv[1])=="--parity" ? datasetParity(argv[2],argv[3]) : 2;
        gradients();
        formats(root/"fmt");
        incremental(root);
        perspective(root);
        search();
        training(root);
    } catch(const std::exception& e) {
        std::cerr<<"neural_value_tests: "<<e.what()<<"\n";
        return 1;
    }
    std::error_code ec;
    // 只清理本测试新建的唯一临时目录。
    fs::remove_all(root,ec);
    std::cout<<"neural_value_tests ok\n";
    return 0;
}
