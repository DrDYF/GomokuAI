#include "Trainer.h"
#include "Json.h"
#include "Sha256.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <thread>

namespace neural {
namespace {
constexpr int N=BoardConst::SIZE, Cells=PolicyNet::Cells;
using Clock=PolicyNet::Clock;
using Triple=std::array<int,3>;

std::vector<Triple> canonicalShape(const std::vector<Point>& moves) {
    std::vector<Triple> best;
    for(int swap=0;swap<2;++swap) for(int sx:{1,-1}) for(int sy:{1,-1}) {
        std::vector<Triple> pts;
        for(std::size_t i=0;i<moves.size();++i) {
            const int a=swap ? moves[i].y : moves[i].x, b=swap ? moves[i].x : moves[i].y;
            pts.push_back({int(i%2),sx*a,sy*b});
        }
        int mx=pts[0][1], my=pts[0][2];
        for(const auto& p:pts) { mx=std::min(mx,p[1]); my=std::min(my,p[2]); }
        for(auto& p:pts) { p[1]-=mx; p[2]-=my; }
        std::sort(pts.begin(),pts.end());
        if(best.empty() || pts<best) best=pts;
    }
    return best;
}

std::string joinShape(const std::vector<Triple>& shape) {
    std::string out;
    for(std::size_t i=0;i<shape.size();++i) {
        if(i) out+='-';
        out+=std::to_string(shape[i][0])+'.'+std::to_string(shape[i][1])+'.'+std::to_string(shape[i][2]);
    }
    return out;
}

bool readFile(const std::filesystem::path& path,std::string& out) {
    std::ifstream in(path,std::ios::binary);
    if(!in) return false;
    std::ostringstream ss;
    ss<<in.rdbuf();
    out=ss.str();
    return !in.bad();
}

bool writeNew(const std::filesystem::path& path,const std::string& text) {
    std::error_code ec;
    if(std::filesystem::exists(path,ec) || ec) return false;
    std::ofstream out(path,std::ios::binary);
    out<<text;
    out.close();
    return static_cast<bool>(out);
}

}

// 与 Python 的 Position 校验同义。
bool replay(const std::vector<Point>& moves,Board& board) {
    board.reset();
    for(Point p:moves) {
        if(!p.isValid() || board.checkWin()!=Stone::Empty || !board.place(p,board.getCurrentPlayer())) return false;
    }
    return board.checkWin()==Stone::Empty;
}

std::string canonicalKey(const std::vector<Point>& moves) {
    return moves.empty() ? std::string() : joinShape(canonicalShape(moves));
}

std::string familyKey(const std::vector<Point>& moves) {
    if(moves.size()<3) return {};
    return "p3-"+joinShape(canonicalShape({moves.begin(),moves.begin()+3}));
}

std::uint64_t Rng::below(std::uint64_t n) {
    // 拒绝采样去掉取模偏差。
    const std::uint64_t limit=~std::uint64_t(0)-(~std::uint64_t(0))%n;
    std::uint64_t v;
    do v=g_(); while(v>=limit);
    return v%n;
}

double Rng::uniform() { return double(g_()>>11)*(1.0/9007199254740992.0); }

double Rng::normal() {
    if(spare_) { spare_=false; return cached_; }
    double u;
    do u=uniform(); while(u<=0);
    const double v=uniform(), r=std::sqrt(-2*std::log(u)), t=6.283185307179586*v;
    cached_=r*std::sin(t);
    spare_=true;
    return r*std::cos(t);
}

Point transformPoint(Point p,int symmetry) {
    // 与 numpy：先 flip(axis=-1)，再 rot90(k, axes=(y,x)) 的格点映射一致。
    if(symmetry&4) p.x=N-1-p.x;
    for(int k=0;k<(symmetry&3);++k) p=Point(p.y,N-1-p.x);
    return p;
}

bool sampleInput(const Sample& s,int symmetry,PolicyNet::Input& input,Target& target) {
    std::vector<Point> moves;
    moves.reserve(s.history.size());
    for(Point p:s.history) moves.push_back(transformPoint(p,symmetry));
    Board board;
    if(!replay(moves,board) || !PolicyNet::encode(board,board.getCurrentPlayer(),input)) return false;
    target.fill(0);
    for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
        const Point q=transformPoint(Point(x,y),symmetry);
        target[q.y*N+q.x]=s.target[y*N+x];
    }
    return true;
}

void initialize(std::uint64_t seed,PolicyNet::Params& params) {
    // He 初始化，扇入与 Python 参考一致；偏置为零。
    Rng rng(seed);
    params.fill(0);
    auto fill=[&](int from,int to,double fanIn) {
        const double scale=std::sqrt(2/fanIn);
        for(int i=from;i<to;++i) params[i]=float(rng.normal()*scale);
    };
    fill(PolicyNet::W1,PolicyNet::B1,125);
    fill(PolicyNet::W2,PolicyNet::B2,72);
    fill(PolicyNet::W3,PolicyNet::B3,8);
}

bool loadDataset(const std::filesystem::path& dir,Dataset& out,std::string& error) {
    std::string manifestText, samplesText;
    if(!readFile(dir/"dataset.json",manifestText) || !readFile(dir/"samples.jsonl",samplesText)) {
        error="无法读取 dataset.json 或 samples.jsonl";
        return false;
    }
    json::Value info;
    if(!json::parse(manifestText,info,error)) { error="dataset.json: "+error; return false; }
    const auto* schema=info.get("schema");
    const auto* kind=info.get("kind");
    const auto* count=info.get("count");
    const auto* digest=info.get("samples_sha256");
    if(!schema || !schema->isInt() || schema->number!=1 || !kind || kind->text!="katagomo-policy-dataset" ||
       kind->type!=json::Value::Type::String) {
        error="不支持的数据集版本或用途";
        return false;
    }
    Dataset data;
    data.datasetSha=sha256Hex(manifestText);
    data.samplesSha=sha256Hex(samplesText);
    if(!count || !count->isInt() || !digest || digest->type!=json::Value::Type::String ||
       digest->text!=data.samplesSha) {
        error="数据集数量字段或 samples_sha256 不符";
        return false;
    }
    std::size_t start=0, line=0;
    while(start<samplesText.size()) {
        std::size_t end=samplesText.find('\n',start);
        if(end==std::string::npos) end=samplesText.size();
        const std::string_view text(samplesText.data()+start,end-start);
        start=end+1;
        ++line;
        const std::string where="第 "+std::to_string(line)+" 行";
        json::Value row;
        if(!json::parse(text,row,error)) { error=where+": "+error; return false; }
        const auto* history=row.get("history");
        const auto* family=row.get("family");
        const auto* policy=row.get("policy");
        if(!history || history->type!=json::Value::Type::Array || !family ||
           family->type!=json::Value::Type::String || !policy || policy->type!=json::Value::Type::Array) {
            error=where+"缺少 history/family/policy";
            return false;
        }
        Sample s;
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
        if(const auto* side=row.get("side")) {
            const char* expect=board.getCurrentPlayer()==Stone::Black ? "black" : "white";
            if(side->type!=json::Value::Type::String || side->text!=expect) {
                error=where+"行动方标签不符";
                return false;
            }
        }
        if(policy->items.size()!=std::size_t(Cells)) { error=where+"策略长度不是 225"; return false; }
        double sum=0;
        std::array<double,Cells> raw{};
        for(int i=0;i<Cells;++i) {
            const auto& v=policy->items[i];
            if(v.type!=json::Value::Type::Number || !std::isfinite(v.number) || v.number<0) {
                error=where+"策略含非法数值";
                return false;
            }
            raw[i]=v.number;
            sum+=v.number;
        }
        if(std::abs(sum-1)>0.001) { error=where+"策略之和偏离 1"; return false; }
        for(Point p:s.history) if(raw[p.y*N+p.x]!=0) { error=where+"已落子点有概率"; return false; }
        for(int i=0;i<Cells;++i) s.target[i]=float(raw[i]/sum);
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

bool splitDataset(const Dataset& data,std::uint64_t seed,double fraction,Split& out,std::string& error) {
    std::vector<const std::string*> families;
    std::vector<const std::vector<Point>*> histories;
    for(const auto& s:data.rows) { families.push_back(&s.family); histories.push_back(&s.history); }
    return splitRows(families,histories,seed,fraction,out,error);
}

bool splitRows(const std::vector<const std::string*>& families,const std::vector<const std::vector<Point>*>& histories,
               std::uint64_t seed,double fraction,Split& out,std::string& error) {
    if(!(fraction>0 && fraction<1)) { error="验证比例应在 0 与 1 之间"; return false; }
    if(families.size()!=histories.size()) { error="切分输入长度不一致"; return false; }
    std::map<std::string,std::string> parent;
    for(const auto* f:families) parent.emplace(*f,*f);
    std::function<std::string(const std::string&)> find=[&](const std::string& k) {
        std::string root=k;
        while(parent[root]!=root) root=parent[root];
        for(std::string cur=k;parent[cur]!=root;) { std::string next=parent[cur]; parent[cur]=root; cur=next; }
        return root;
    };
    std::map<std::string,std::string> owners;
    for(std::size_t r=0;r<families.size();++r) {
        const auto [it,fresh]=owners.emplace(canonicalKey(*histories[r]),*families[r]);
        if(fresh) continue;
        auto a=find(it->second), b=find(*families[r]);
        if(a>b) std::swap(a,b);
        parent[b]=a;
    }
    std::map<std::string,std::vector<std::string>> components;
    for(const auto& [family,_]:parent) components[find(family)].push_back(family);
    if(components.size()<2) { error="排除同盘泄漏后不足两个可独立划分的家族组"; return false; }
    std::vector<std::string> ids;
    for(const auto& [root,_]:components) ids.push_back(root);
    Rng rng(seed^0x5eedf00dULL);
    for(std::size_t i=ids.size();i>1;--i) std::swap(ids[i-1],ids[rng.below(i)]);
    const auto nv=std::min<std::size_t>(ids.size()-1,
        std::max<std::size_t>(1,std::size_t(std::nearbyint(double(ids.size())*fraction))));
    std::set<std::string> valid(ids.begin(),ids.begin()+nv);
    Split split;
    for(std::size_t i=0;i<ids.size();++i) (i<nv ? split.validGroups : split.trainGroups).push_back(components[ids[i]]);
    for(std::size_t i=0;i<families.size();++i)
        (valid.count(find(*families[i])) ? split.valid : split.train).push_back(i);
    out=std::move(split);
    return true;
}
double lossAndGradient(const PolicyNet::Params& params,const PolicyNet::Input& input,const Target& target,
                       Gradient* grad,std::array<double,Cells>* prob) {
    PolicyNet::Activations act;
    PolicyNet::Logits z;
    if(!PolicyNet::forward(params,input,act,z,Clock::time_point::max())) return std::numeric_limits<double>::quiet_NaN();
    // 已落子点不参与 softmax，与推理端只在空点上取策略的口径相同。
    double top=-std::numeric_limits<double>::infinity();
    std::array<bool,Cells> legal{};
    for(int i=0;i<Cells;++i) {
        legal[i]=input[i]==0 && input[Cells+i]==0;
        if(legal[i]) top=std::max(top,double(z[i]));
    }
    if(!std::isfinite(top)) return std::numeric_limits<double>::quiet_NaN();
    double sum=0, dot=0;
    std::array<double,Cells> p{};
    for(int i=0;i<Cells;++i) if(legal[i]) { p[i]=std::exp(double(z[i])-top); sum+=p[i]; }
    for(int i=0;i<Cells;++i) { p[i]/=sum; if(target[i]>0) dot+=double(target[i])*z[i]; }
    const double loss=top+std::log(sum)-dot;
    if(prob) *prob=p;
    if(!grad) return loss;
    std::array<double,Cells> dz{};
    for(int i=0;i<Cells;++i) if(legal[i]) dz[i]=p[i]-target[i];
    backprop(params,input,act,dz,*grad);
    return loss;
}

void backprop(const PolicyNet::Params& params,const PolicyNet::Input& input,const PolicyNet::Activations& act,
              const std::array<double,Cells>& dz,Gradient& g) {
    const float* w=params.data();
    std::vector<double> dh2(PolicyNet::Channels*Cells,0.0), dh1(PolicyNet::Channels*Cells,0.0);
    for(int o=0;o<8;++o) {
        double gw=0;
        for(int i=0;i<Cells;++i) {
            const double h=act.second[o*Cells+i];
            gw+=dz[i]*h;
            if(h>0) dh2[o*Cells+i]=dz[i]*w[PolicyNet::W3+o];
        }
        g[PolicyNet::W3+o]+=gw;
    }
    for(int i=0;i<Cells;++i) g[PolicyNet::B3]+=dz[i];
    // 第二层：3x3、扩张 2；盘外零填充，对应格的梯度直接跳过。
    for(int o=0;o<8;++o) {
        const double* d=dh2.data()+o*Cells;
        for(int i=0;i<Cells;++i) g[PolicyNet::B2+o]+=d[i];
        for(int c=0;c<8;++c) {
            const float* h=act.first.data()+c*Cells;
            double* back=dh1.data()+c*Cells;
            for(int ky=0;ky<3;++ky) for(int kx=0;kx<3;++kx) {
                const int dy=(ky-1)*2, dx=(kx-1)*2, idx=PolicyNet::W2+((o*8+c)*3+ky)*3+kx;
                const double wk=w[idx];
                double acc=0;
                for(int y=std::max(0,-dy);y<std::min(N,N-dy);++y)
                    for(int x=std::max(0,-dx);x<std::min(N,N-dx);++x) {
                        const double dv=d[y*N+x];
                        if(dv==0) continue;
                        const int src=(y+dy)*N+x+dx;
                        acc+=dv*h[src];
                        back[src]+=dv*wk;
                    }
                g[idx]+=acc;
            }
        }
    }
    for(int i=0;i<PolicyNet::Channels*Cells;++i) if(!(act.first[i]>0)) dh1[i]=0;
    // 第一层：5x5、无扩张，输入即编码平面。
    for(int o=0;o<8;++o) {
        const double* d=dh1.data()+o*Cells;
        for(int i=0;i<Cells;++i) g[PolicyNet::B1+o]+=d[i];
        for(int c=0;c<5;++c) {
            const float* x0=input.data()+c*Cells;
            for(int ky=0;ky<5;++ky) for(int kx=0;kx<5;++kx) {
                const int dy=ky-2, dx=kx-2;
                double acc=0;
                for(int y=std::max(0,-dy);y<std::min(N,N-dy);++y)
                    for(int x=std::max(0,-dx);x<std::min(N,N-dx);++x)
                        acc+=d[y*N+x]*x0[(y+dy)*N+x+dx];
                g[PolicyNet::W1+((o*5+c)*5+ky)*5+kx]+=acc;
            }
        }
    }
}
bool evaluate(const PolicyNet::Params& params,const Dataset& data,const std::vector<std::size_t>& rows,
              Metrics& out,std::string& error) {
    if(rows.empty()) { error="评估集为空"; return false; }
    std::map<std::string,std::pair<std::array<double,5>,std::size_t>> groups;
    for(std::size_t r:rows) {
        if(r>=data.rows.size()) { error="评估行号越界"; return false; }
        const Sample& s=data.rows[r];
        PolicyNet::Input input;
        Target target;
        std::array<double,Cells> prob;
        if(!sampleInput(s,0,input,target)) { error="评估样本无法编码"; return false; }
        const double loss=lossAndGradient(params,input,target,nullptr,&prob);
        if(!std::isfinite(loss)) { error="评估出现非有限损失"; return false; }
        int best=0;
        double ent=0;
        for(int i=0;i<Cells;++i) {
            if(target[i]>target[best]) best=i;
            if(target[i]>0) ent-=double(target[i])*std::log(double(target[i]));
        }
        std::array<int,Cells> order;
        std::iota(order.begin(),order.end(),0);
        // 分数相同取较小格号，与 numpy argsort(kind="stable") 一致。
        std::stable_sort(order.begin(),order.end(),[&](int a,int b) { return prob[a]>prob[b]; });
        auto& g=groups[s.family];
        const std::array<double,5> v{loss,loss-ent,double(order[0]==best),
            double(order[0]==best || order[1]==best || order[2]==best),
            std::log(double(Cells-int(s.history.size())))};
        for(int k=0;k<5;++k) g.first[k]+=v[k];
        ++g.second;
    }
    std::array<double,5> mean{};
    for(const auto& [_,g]:groups) for(int k=0;k<5;++k) mean[k]+=g.first[k]/double(g.second);
    for(double& v:mean) v/=double(groups.size());
    out=Metrics{mean[0],mean[1],mean[2],mean[3],mean[4],rows.size(),groups.size()};
    return true;
}

std::string metricsJson(const Metrics& m) {
    return "{\"cross_entropy\": "+json::number(m.crossEntropy)+
        ", \"kl_teacher_student\": "+json::number(m.klTeacherStudent)+
        ", \"teacher_top1\": "+json::number(m.teacherTop1)+
        ", \"teacher_top3\": "+json::number(m.teacherTop3)+
        ", \"uniform_legal_cross_entropy\": "+json::number(m.uniformLegalCrossEntropy)+
        ", \"rows\": "+std::to_string(m.rows)+", \"families\": "+std::to_string(m.families)+"}";
}
namespace {
std::string groupsJson(const std::vector<std::vector<std::string>>& groups) {
    std::string out="[";
    for(std::size_t i=0;i<groups.size();++i) {
        out+=i ? ", [" : "[";
        for(std::size_t j=0;j<groups[i].size();++j) out+=(j ? ", " : "")+json::quote(groups[i][j]);
        out+="]";
    }
    return out+"]";
}

// 每个样本独立求梯度，再按样本顺序合并：求和顺序与线程数无关，线程数不同结果也逐位相同。
bool batchGradient(const PolicyNet::Params& params,const std::vector<PolicyNet::Input>& xs,
                   const std::vector<Target>& ys,int threads,Gradient& total,double& lossSum) {
    const std::size_t n=xs.size();
    const std::size_t parts=std::max<std::size_t>(1,std::min<std::size_t>(std::size_t(threads),n));
    std::vector<Gradient> grads(n);
    std::vector<double> losses(n,0);
    auto work=[&](std::size_t part) {
        for(std::size_t i=part;i<n;i+=parts) {
            grads[i].fill(0);
            losses[i]=lossAndGradient(params,xs[i],ys[i],&grads[i]);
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

bool train(const TrainConfig& config,TrainResult& result,std::string& error) {
    if(config.epochs<1 || config.batchSize<1 || config.threads<1 || config.threads>64 ||
       !std::isfinite(config.learningRate) || !(config.learningRate>0 && config.learningRate<=1) ||
       !(config.validationFraction>0 && config.validationFraction<1)) {
        error="非法训练参数";
        return false;
    }
    std::error_code ec;
    if(std::filesystem::exists(config.out,ec) || ec) { error="输出目录已存在："+config.out.string(); return false; }
    Dataset data;
    if(!loadDataset(config.data,data,error)) return false;
    Split split;
    if(!splitDataset(data,config.seed,config.validationFraction,split,error)) return false;
    if(split.train.empty() || split.valid.empty()) { error="训练集或验证集为空"; return false; }
    PolicyNet::Params w;
    std::string initSha;
    if(config.init.empty()) initialize(config.seed,w);
    else {
        std::ifstream in(config.init,std::ios::binary);
        if(!PolicyNet::parse(in,w)) { error="初始权重无法加载："+config.init.string(); return false; }
        initSha=sha256File(config.init);
    }
    Metrics initial;
    if(!evaluate(w,data,split.valid,initial,error)) return false;
    std::vector<double> m(PolicyNet::ParamCount,0), v(PolicyNet::ParamCount,0);
    // 洗牌与增强用独立流，避免改切分种子时连带改变训练顺序的含义。
    Rng rng(config.seed*0x9e3779b97f4a7c15ULL+1);
    long long step=0;
    int bestEpoch=0;
    double bestCe=std::numeric_limits<double>::infinity();
    PolicyNet::Params best{};
    std::vector<std::string> curve;
    Metrics selected;
    std::vector<std::size_t> order=split.train;
    for(int epoch=1;epoch<=config.epochs;++epoch) {
        for(std::size_t i=order.size();i>1;--i) std::swap(order[i-1],order[rng.below(i)]);
        double lossSum=0;
        for(std::size_t start=0;start<order.size();start+=std::size_t(config.batchSize)) {
            const std::size_t end=std::min(order.size(),start+std::size_t(config.batchSize));
            std::vector<PolicyNet::Input> xs(end-start);
            std::vector<Target> ys(end-start);
            for(std::size_t i=start;i<end;++i)
                if(!sampleInput(data.rows[order[i]],int(rng.below(8)),xs[i-start],ys[i-start])) {
                    error="训练样本无法编码";
                    return false;
                }
            Gradient g;
            if(!batchGradient(w,xs,ys,config.threads,g,lossSum)) { error="非有限梯度或损失，未导出候选权重"; return false; }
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
        Metrics measured;
        if(!evaluate(w,data,split.valid,measured,error)) return false;
        const double trainCe=lossSum/double(order.size());
        curve.push_back("{\"epoch\": "+std::to_string(epoch)+", \"augmented_training_cross_entropy\": "+
                        json::number(trainCe)+", \"validation_family_mean\": "+metricsJson(measured)+"}");
        if(measured.crossEntropy<bestCe && PolicyNet::acceptable(w)) {
            bestCe=measured.crossEntropy; bestEpoch=epoch; best=w; selected=measured;
        }
        if(config.progress)
            std::cerr<<"epoch "<<epoch<<": train_ce="<<trainCe<<" val_ce="<<measured.crossEntropy<<std::endl;
    }
    if(!bestEpoch) { error="没有可导出的有限验证结果"; return false; }
    if(!std::filesystem::create_directories(config.out,ec) || ec) { error="无法新建输出目录"; return false; }
    const auto policyPath=config.out/"policy.bin";
    if(!PolicyNet::write(policyPath,best)) { error="policy.bin 写出失败"; return false; }
    // 回读导出文件，用推理端同一路径对照训练端前向；不一致说明格式或编码分叉，权重不可用。
    double parity=0;
    std::size_t parityRows=0;
    {
        PolicyNet net;
        bool ok=net.load(policyPath.string());
        for(std::size_t i=0;ok && i<split.valid.size() && parityRows<32;++i,++parityRows) {
            const Sample& s=data.rows[split.valid[i]];
            Board board;
            PolicyNet::Input input;
            Target t;
            PolicyNet::Activations act;
            PolicyNet::Logits a, b;
            ok=replay(s.history,board) && sampleInput(s,0,input,t) &&
               PolicyNet::forward(best,input,act,a,Clock::time_point::max()) &&
               net.infer(board,board.getCurrentPlayer(),b,Clock::time_point::max());
            for(int k=0;ok && k<Cells;++k) parity=std::max(parity,double(std::abs(a[k]-b[k])));
        }
        if(!ok || parity>1e-5) {
            std::filesystem::remove(policyPath,ec);
            error="导出权重回读校验失败，已删除 policy.bin";
            return false;
        }
    }
    std::vector<std::string> curveRows=curve;
    std::string epochs="[";
    for(std::size_t i=0;i<curveRows.size();++i) epochs+=(i ? ",\n    " : "\n    ")+curveRows[i];
    epochs+="\n  ]";
    const std::string splitText="{\n  \"validation_groups\": "+groupsJson(split.validGroups)+
        ",\n  \"training_groups\": "+groupsJson(split.trainGroups)+
        ",\n  \"training_rows\": "+std::to_string(split.train.size())+
        ",\n  \"validation_rows\": "+std::to_string(split.valid.size())+"\n}\n";
    const auto splitPath=config.out/"split.json";
    if(!writeNew(splitPath,splitText)) { std::filesystem::remove(policyPath,ec); error="split.json 写出失败"; return false; }
    const std::string policySha=sha256File(policyPath);
    const auto policyBytes=std::filesystem::file_size(policyPath,ec);
    std::string report="{\n  \"schema\": 1,\n  \"kind\": \"neural-policy-training\",\n  \"format\": \"GMPOL001\""
        ",\n  \"data\": "+json::quote(std::filesystem::absolute(config.data).u8string())+
        ",\n  \"dataset_sha256\": "+json::quote(data.datasetSha)+
        ",\n  \"samples_sha256\": "+json::quote(data.samplesSha)+
        ",\n  \"split_sha256\": "+json::quote(sha256File(splitPath))+
        ",\n  \"seed\": "+std::to_string(config.seed)+
        ",\n  \"epochs\": "+std::to_string(config.epochs)+
        ",\n  \"batch_size\": "+std::to_string(config.batchSize)+
        ",\n  \"threads\": "+std::to_string(config.threads)+
        ",\n  \"learning_rate\": "+json::number(config.learningRate)+
        ",\n  \"validation_fraction\": "+json::number(config.validationFraction)+
        ",\n  \"init\": "+(config.init.empty() ? std::string("null") : json::quote(config.init.u8string()))+
        ",\n  \"init_sha256\": "+(initSha.empty() ? std::string("null") : json::quote(initSha))+
        ",\n  \"optimizer\": \"Adam\",\n  \"device\": \"C++ CPU\""
        ",\n  \"augmentation\": \"one uniform D4 per training sample per epoch\""
        ",\n  \"initial_validation_family_mean\": "+metricsJson(initial)+
        ",\n  \"epochs_log\": "+epochs+
        ",\n  \"trainable_parameters\": "+std::to_string(PolicyNet::ParamCount)+
        ",\n  \"selected_epoch\": "+std::to_string(bestEpoch)+
        ",\n  \"selected_validation_family_mean\": "+metricsJson(selected)+
        ",\n  \"policy_sha256\": "+json::quote(policySha)+
        ",\n  \"policy_bytes\": "+std::to_string(policyBytes)+
        ",\n  \"parity_max_abs\": "+json::number(parity)+
        ",\n  \"parity_rows\": "+std::to_string(parityRows)+
        ",\n  \"trainer_sha256\": "+(config.trainerSha.empty() ? std::string("null") : json::quote(config.trainerSha))+
        ",\n  \"limitation\": \"验证家族用来选择权重；这里只验证教师策略拟合。不得据此推断实战胜率或达到 Rapfi 水平。\"\n}\n";
    if(policySha.empty() || ec || !writeNew(config.out/"training.json",report)) {
        std::filesystem::remove(policyPath,ec);
        error="training.json 写出失败，已删除 policy.bin";
        return false;
    }
    result.selectedEpoch=bestEpoch;
    result.initial=initial;
    result.selected=selected;
    result.policySha=policySha;
    result.parityMaxAbs=parity;
    result.parityRows=parityRows;
    return true;
}
}
