// C++ 训练器自检：梯度、增强、切分、复现与导出都要在没有 Python 的机器上可验证。
#include "Json.h"
#include "Sha256.h"
#include "Trainer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {
using namespace neural;
using Net=PolicyNet;
constexpr int N=BoardConst::SIZE;

void require(bool ok,const std::string& msg) {
    if(!ok) throw std::runtime_error(msg);
}

void hashes() {
    require(sha256Hex("")=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","sha256 空串");
    require(sha256Hex("abc")=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","sha256 abc");
    require(sha256Hex(std::string(1000,'a'))==sha256Hex(std::string(1000,'a')),"sha256 稳定");
}

void parser() {
    json::Value v;
    std::string e;
    require(json::parse("{\"a\": [1, 2.5, -3e2], \"b\": \"x\\n\"}",v,e),"合法 JSON 被拒："+e);
    require(v.get("a") && v.get("a")->items.size()==3 && v.get("a")->items[2].number==-300,"JSON 数值");
    require(!json::parse("{} x",v,e),"尾随内容");
    require(!json::parse("[NaN]",v,e),"NaN");
    require(!json::parse("[Infinity]",v,e),"Infinity");
    require(!json::parse("{\"a\":1,\"a\":2}",v,e),"重复键");
    require(!json::parse("\"\\q\"",v,e),"非法转义");
    require(!json::parse(std::string(500,'[')+std::string(500,']'),v,e),"过深嵌套");
    double back=0;
    require(json::parse(json::number(0.1),v,e) && v.number==0.1,"number 往返");
    (void)back;
}

Board play(const std::vector<Point>& moves) {
    Board b;
    b.reset();
    for(Point p:moves) require(b.place(p,b.getCurrentPlayer()),"测试棋谱非法");
    return b;
}
const std::vector<Point> GameA{{7,7},{8,8},{7,8},{9,9},{7,9}};
// 与 GameA 终局同盘、着序不同且前三手形状不同，用来检查跨家族的同盘泄漏。
const std::vector<Point> GameB{{7,9},{9,9},{7,8},{8,8},{7,7}};

Target nearTarget(const std::vector<Point>& moves) {
    Board b=play(moves);
    Target t{};
    std::vector<int> cells;
    const Point last=moves.back();
    for(int dy=-1;dy<=1;++dy) for(int dx=-2;dx<=2;++dx) {
        const Point p(last.x+dx,last.y+dy);
        if(p.isValid() && b.at(p)==Stone::Empty) cells.push_back(p.y*N+p.x);
    }
    require(!cells.empty(),"夹具没有空点");
    // 非均匀目标，避免梯度检查只验证到对称情形。
    double sum=0;
    for(std::size_t i=0;i<cells.size();++i) sum+=double(i+1);
    for(std::size_t i=0;i<cells.size();++i) t[cells[i]]=float(double(i+1)/sum);
    return t;
}

void gradients() {
    Sample s;
    s.history=GameA;
    s.target=nearTarget(GameA);
    Net::Input input;
    Target target;
    require(sampleInput(s,0,input,target),"梯度样本编码失败");
    Net::Params p;
    initialize(7,p);
    for(int o=0;o<8;++o) { p[Net::B1+o]=0.05f; p[Net::B2+o]=0.05f; }
    Gradient g{};
    const double base=lossAndGradient(p,input,target,&g);
    require(std::isfinite(base),"损失非有限");
    // 扰动若让任何格跨过 ReLU 拐点，差分就不再逼近导数；只比较激活符号模式不变的参数。
    auto pattern=[&](const Net::Params& q) {
        Net::Activations act;
        Net::Logits z;
        require(Net::forward(q,input,act,z,Net::Clock::time_point::max()),"前向失败");
        std::vector<bool> on;
        for(float v:act.first) on.push_back(v>0);
        for(float v:act.second) on.push_back(v>0);
        return on;
    };
    const auto basePattern=pattern(p);
    const int blocks[7]={Net::W1,Net::B1,Net::W2,Net::B2,Net::W3,Net::B3,Net::ParamCount};
    int checked=0;
    for(int b=0;b<6;++b) {
        std::vector<int> idx;
        for(int k=blocks[b];k<blocks[b+1];++k) idx.push_back(k);
        std::sort(idx.begin(),idx.end(),[&](int x,int y) { return std::abs(g[x])>std::abs(g[y]); });
        int inBlock=0;
        for(std::size_t j=0;j<idx.size() && inBlock<3;++j) {
            const int k=idx[j];
            for(float eps:{1e-2f,3e-3f,1e-3f}) {
                Net::Params hiP=p, loP=p;
                hiP[k]=p[k]+eps;
                loP[k]=p[k]-eps;
                if(pattern(hiP)!=basePattern || pattern(loP)!=basePattern) continue;
                const double lp=lossAndGradient(hiP,input,target,nullptr);
                const double lm=lossAndGradient(loP,input,target,nullptr);
                const double num=(lp-lm)/(double(hiP[k])-double(loP[k]));
                // 前向是 float，差分噪声约 1e-4 量级。
                require(std::abs(num-g[k])<=1e-3+1e-2*std::abs(g[k]),
                        "梯度不符 k="+std::to_string(k)+" num="+std::to_string(num)+" ana="+std::to_string(g[k]));
                ++inBlock;
                break;
            }
        }
        require(inBlock>=1,"参数块 "+std::to_string(b)+" 找不到远离 ReLU 拐点的可检参数");
        checked+=inBlock;
    }
    require(checked>=10,"梯度检查数量过少："+std::to_string(checked));
    // 沿负梯度走一小步，损失必须下降：防止符号整体反了却仍通过逐项比对。
    Net::Params q=p;
    for(int k=0;k<Net::ParamCount;++k) q[k]=float(p[k]-1e-3*g[k]);
    require(lossAndGradient(q,input,target,nullptr)<base,"负梯度方向损失未下降");
}

void symmetries() {
    require(transformPoint(Point(1,0),1).x==0 && transformPoint(Point(1,0),1).y==13,"rot90 与 numpy 不一致");
    require(transformPoint(Point(1,0),4).x==13 && transformPoint(Point(1,0),4).y==0,"flip 与 numpy 不一致");
    Sample s;
    s.history=GameA;
    s.target=nearTarget(GameA);
    Net::Input base;
    Target t0;
    require(sampleInput(s,0,base,t0),"恒等变换失败");
    std::set<std::vector<int>> seen;
    for(int sym=0;sym<8;++sym) {
        Net::Input in;
        Target t;
        require(sampleInput(s,sym,in,t),"D4 编码失败");
        double sum=0;
        for(float v:t) sum+=v;
        require(std::abs(sum-1)<1e-5,"D4 后目标之和不为 1");
        std::vector<int> image;
        for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
            const Point q=transformPoint(Point(x,y),sym);
            const int a=y*N+x, b=q.y*N+q.x;
            image.push_back(b);
            for(int c=0;c<Net::Planes;++c) require(in[c*Net::Cells+b]==base[c*Net::Cells+a],"平面未随对称移动");
            require(t[b]==t0[a],"目标未随对称移动");
            if(in[b]!=0 || in[Net::Cells+b]!=0) require(t[b]==0,"已落子点有目标概率");
        }
        const Point last=transformPoint(GameA.back(),sym);
        require(in[2*Net::Cells+last.y*N+last.x]==1,"最后一手平面错位");
        require(seen.insert(image).second,"D4 映射出现重复");
    }
}
namespace fs=std::filesystem;

std::string historyJson(const std::vector<Point>& moves) {
    std::string out="[";
    for(std::size_t i=0;i<moves.size();++i)
        out+=(i ? ",[" : "[")+std::to_string(moves[i].x)+","+std::to_string(moves[i].y)+"]";
    return out+"]";
}

fs::path writeDataset(const fs::path& dir) {
    // 五盘不同开局，加一盘与 GameA 同终局但开局不同的 GameB。
    const std::vector<std::vector<Point>> games{
        GameA, GameB,
        {{7,7},{6,6},{8,7},{6,7},{9,8},{5,5}},
        {{3,3},{4,4},{3,5},{5,3},{2,6},{6,2}},
        {{11,4},{10,5},{12,6},{9,4},{11,7},{13,3}},
        {{2,11},{4,12},{3,9},{5,10},{1,13},{6,8}},
        {{12,12},{11,10},{10,12},{13,11},{9,13},{12,9}},
    };
    fs::create_directories(dir);
    std::string rows;
    int count=0;
    for(const auto& g:games) for(std::size_t len=3;len<=g.size();++len) {
        const std::vector<Point> h(g.begin(),g.begin()+len);
        const Target t=nearTarget(h);
        std::string policy="[";
        for(int i=0;i<Net::Cells;++i) policy+=(i ? "," : "")+json::number(t[i]);
        rows+="{\"history\": "+historyJson(h)+", \"family\": "+json::quote(familyKey(h))+
              ", \"side\": \""+(len%2 ? "white" : "black")+"\", \"policy\": "+policy+"]}\n";
        ++count;
    }
    std::ofstream(dir/"samples.jsonl",std::ios::binary)<<rows;
    std::ofstream(dir/"dataset.json",std::ios::binary)
        <<"{\"schema\": 1, \"kind\": \"katagomo-policy-dataset\", \"count\": "<<count
        <<", \"samples_sha256\": \""<<sha256Hex(rows)<<"\"}\n";
    return dir;
}

void splits(const fs::path& data) {
    Dataset d;
    std::string e;
    require(loadDataset(data,d,e),"夹具数据集加载失败："+e);
    require(familyKey(GameA)!=familyKey(GameB) && canonicalKey(GameA)==canonicalKey(GameB),"夹具前提不成立");
    for(std::uint64_t seed=1;seed<=20;++seed) {
        Split s;
        require(splitDataset(d,seed,0.3,s,e),"切分失败："+e);
        require(!s.train.empty() && !s.valid.empty() && s.train.size()+s.valid.size()==d.rows.size(),"切分行数");
        std::set<std::string> tf, vf, tc, vc;
        for(auto i:s.train) { tf.insert(d.rows[i].family); tc.insert(canonicalKey(d.rows[i].history)); }
        for(auto i:s.valid) { vf.insert(d.rows[i].family); vc.insert(canonicalKey(d.rows[i].history)); }
        for(const auto& f:vf) require(!tf.count(f),"家族跨越训练/验证");
        for(const auto& c:vc) require(!tc.count(c),"同盘跨越训练/验证");
    }
    // 改坏一个字节，指纹必须拒绝。
    const fs::path bad=data.parent_path()/"bad-data";
    fs::create_directories(bad);
    fs::copy_file(data/"dataset.json",bad/"dataset.json");
    std::string text;
    { std::ifstream in(data/"samples.jsonl",std::ios::binary); std::ostringstream ss; ss<<in.rdbuf(); text=ss.str(); }
    text[text.find("0.")+2]^=1;
    std::ofstream(bad/"samples.jsonl",std::ios::binary)<<text;
    require(!loadDataset(bad,d,e),"篡改样本未被拒绝");
}

void training(const fs::path& root,const fs::path& data) {
    auto run=[&](const char* name,int threads) {
        TrainConfig c;
        c.data=data; c.out=root/name; c.epochs=3; c.seed=5; c.batchSize=4; c.threads=threads;
        TrainResult r;
        std::string e;
        require(train(c,r,e),std::string("训练失败：")+e);
        require(std::isfinite(r.selected.crossEntropy) && r.selected.crossEntropy<=r.initial.crossEntropy+1e-9,
                "选中权重的验证 CE 高于初始");
        require(r.parityMaxAbs<=1e-5 && r.parityRows>0,"导出回读奇偶校验");
        for(const char* f:{"policy.bin","split.json","training.json"}) require(fs::exists(c.out/f),"缺少产物");
        Net net;
        require(net.load((c.out/"policy.bin").string()),"导出权重无法加载");
        Net::Logits z;
        require(net.infer(play(GameA),Stone::White,z,Net::Clock::now()+std::chrono::seconds(5)),"导出权重无法推理");
        json::Value report;
        std::ifstream in(c.out/"training.json",std::ios::binary);
        std::ostringstream ss; ss<<in.rdbuf();
        require(json::parse(ss.str(),report,e) && report.get("policy_sha256") &&
                report.get("policy_sha256")->text==r.policySha,"training.json 不合法");
        return r.policySha;
    };
    const std::string a=run("run-a",1), b=run("run-b",1), c=run("run-c",3);
    require(a==b,"同 seed 两次训练权重不同");
    require(a==c,"线程数改变了训练结果");
    TrainConfig again;
    again.data=data; again.out=root/"run-a";
    TrainResult r;
    std::string e;
    require(!train(again,r,e),"覆盖已有输出目录未被拒绝");
}

void corrupt() {
    Net::Params p;
    initialize(3,p);
    std::string blob="GMPOL001";
    for(float v:p) { char b[4]; std::memcpy(b,&v,4); blob.append(b,4); }
    auto accepts=[](const std::string& bytes) { std::istringstream in(bytes); Net::Params q; return Net::parse(in,q); };
    require(accepts(blob),"合法权重被拒");
    require(!accepts(blob.substr(0,blob.size()-1)),"截断未拒绝");
    require(!accepts(blob+'x'),"尾随字节未拒绝");
    std::string magic=blob; magic[7]='2';
    require(!accepts(magic),"错误 magic 未拒绝");
    std::string nan=blob;
    const float q=std::numeric_limits<float>::quiet_NaN();
    std::memcpy(&nan[8+4*10],&q,4);
    require(!accepts(nan),"NaN 未拒绝");
}
}

int main() {
    const fs::path root=fs::temp_directory_path()/("gomoku-neural-train-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        hashes();
        parser();
        gradients();
        symmetries();
        const fs::path data=writeDataset(root/"data");
        splits(data);
        training(root,data);
        corrupt();
    } catch(const std::exception& e) {
        std::cerr<<"neural_train_tests: "<<e.what()<<"\n";
        return 1;
    }
    std::error_code ec;
    // 只清理本测试新建的唯一临时目录。
    fs::remove_all(root,ec);
    std::cout<<"neural_train_tests ok\n";
    return 0;
}
