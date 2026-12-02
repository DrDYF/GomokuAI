#include "ai/AIEngine.h"
#include "ai/SearchText.h"
#ifdef CHALLENGER_BUILD
#include "Policy.h"
#endif
#ifdef GOMOKU_NEURAL
#include "PolicyNet.h"
#include "ValueNet.h"
#include "IncrementalValue.h"
#endif
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {
#ifdef GOMOKU_NEURAL
struct NeuralAdapter final : RootPolicy {
    neural::PolicyNet net;
    bool infer(const Board& b,Stone s,std::array<float,225>& logits,std::chrono::steady_clock::time_point end,
               const std::atomic<bool>* cancel) const override { return net.infer(b,s,logits,end,cancel); }
};
struct ValueAdapter final : LeafValue {
    neural::ValueNet net;
    std::unique_ptr<neural::IncrementalValue> incremental;
    bool value(const Board& b,Stone s,float& out) const override {
        if(incremental) return incremental->evaluate(b,s,out);
        return net.evaluate(b,s,out,neural::ValueNet::Clock::time_point::max());
    }
};
#endif
bool triple(const std::string& line, Point& p, int& field) {
    std::istringstream row(line);
    char c,d;
    return (row>>p.x>>c>>p.y>>d>>field) && c==',' && d==',' && p.isValid() &&
           (field==1 || field==2) && (row>>std::ws).eof();
}
bool integer(const std::string& s,int& value) {
    const auto r=std::from_chars(s.data(),s.data()+s.size(),value);
    return r.ec==std::errc{} && r.ptr==s.data()+s.size();
}
}
int main(int argc,char** argv) {
    SearchOptions options;
#ifdef CHALLENGER_BUILD
    std::string profile;
#ifdef GOMOKU_NEURAL
    NeuralAdapter adapter;
    ValueAdapter valueAdapter;
    std::vector<char*> rest{argv[0]};
    std::string path,mode,valuePath,backend;
    int valueScale=0, valueMaxPly=64, valueShare=100;
    bool valueSeen=false;
    for(int i=1;i<argc;i+=2) {
        if(i+1>=argc) return 2;
        const std::string key=argv[i];
        if(key=="--model" && path.empty()) path=argv[i+1];
        else if(key=="--nn" && mode.empty()) mode=argv[i+1];
        else if(key=="--value-model" && valuePath.empty()) valuePath=argv[i+1];
        else if(key=="--value-backend" && backend.empty()) backend=argv[i+1];
        else if(key=="--value-scale" && !valueSeen) {
            if(!integer(argv[i+1],valueScale) || valueScale<0 || valueScale>1000000) return 2;
            valueSeen=true;
        }
        else if(key=="--value-max-ply") { if(!integer(argv[i+1],valueMaxPly) || valueMaxPly<0 || valueMaxPly>64) return 2; }
        else if(key=="--value-share") { if(!integer(argv[i+1],valueShare) || valueShare<1 || valueShare>100) return 2; }
        else { rest.push_back(argv[i]); rest.push_back(argv[i+1]); }
    }
    if(backend.empty()) backend="full";
    if((backend!="full" && backend!="incremental") || (valueScale>0 && valuePath.empty()) ||
       (mode!="on" && mode!="off" && mode!="optional") || (path.empty() && !(mode=="off" && !valuePath.empty())) ||
       !challenger::parse(static_cast<int>(rest.size()),rest.data(),options,profile)) return 2;
    // 比赛配置必须能加载对应权重；交互实验可以明确选择缺模型时回退。
    const bool loaded=!path.empty() && adapter.net.load(path);
    if(!loaded && !path.empty() && mode!="optional") { std::cerr<<"invalid neural model\n"; return 2; }
    if(loaded && mode!="off") options.rootPolicy=&adapter;
    // 估值网独立于策略开关：给了模型就必须能加载，scale=0 等价于关闭（同二进制对照用）。
    if(!valuePath.empty() && !valueAdapter.net.load(valuePath)) { std::cerr<<"invalid value model\n"; return 2; }
    if(valueAdapter.net.loaded() && valueScale>0) {
        if(backend=="incremental") valueAdapter.incremental=std::make_unique<neural::IncrementalValue>(valueAdapter.net);
        options.leafValue=&valueAdapter;
        options.valueScale=valueScale;
        options.valueMaxPly=valueMaxPly;
        options.valueSharePercent=valueShare;
    }
#else
    if(!challenger::parse(argc,argv,options,profile)) return 2;
#endif
#else
    if(argc==2 && std::string(argv[1])=="--threat") {
        options.hybridTactics=true;
        options.vcfMaxAttackMoves=6;
    } else if(argc!=1) return 2;
#endif
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    int ms=60000;
    std::unique_ptr<AIEngine> engine;
    for(std::string line;std::getline(std::cin,line);) {
        if(!line.empty() && line.back()=='\r') line.pop_back();
        if(line=="END") break;
        if(line=="ABOUT") {
#ifdef CHALLENGER_BUILD
#ifdef GOMOKU_NEURAL
            std::cout<<"name=\"GomokuAI-neural-"<<profile<<"\",version=\"1\"\n";
#else
            std::cout<<"name=\"GomokuAI-challenger-"<<profile<<"\",version=\"1\"\n";
#endif
#else
            std::cout<<"name=\"GomokuAI-local\",version=\"1\"\n";
#endif
            std::cout<<std::flush; continue;
        }
        if(line=="START 15" || (line=="RESTART" && engine)) {
            engine=std::make_unique<AIEngine>();
            std::cout<<"OK\n"<<std::flush; continue;
        }
        if(line.rfind("INFO ",0)==0) {
            std::istringstream info(line.substr(5));
            std::string key,text; int value=0;
            info>>key>>text;
            if(key=="timeout_turn" && integer(text,value) && value>0) ms=value;
            else if(key=="timeout_turn" || (key=="rule" && text!="0") ||
                    (key=="thread_num" && text!="1"))
                std::cout<<"ERROR unsupported configuration\n"<<std::flush;
            continue;
        }
        if(!engine || (line!="BOARD" && line!="BEGIN")) {
            std::cout<<"UNKNOWN unsupported command\n"<<std::flush; continue;
        }
        Board board;
        bool valid=true;
        if(line=="BOARD") {
            std::vector<Point> own,other;
            bool ended=false;
            while(std::getline(std::cin,line)) {
                if(!line.empty() && line.back()=='\r') line.pop_back();
                if(line=="DONE") { ended=true; break; }
                Point p; int field=0;
                if(!triple(line,p,field) || own.size()+other.size()>=225) valid=false;
                else (field==1 ? own : other).push_back(p);
            }
            // BOARD 的 1/2 指本方/对方；由棋子数恢复黑白，按各自历史重放。
            valid=valid && ended && (own.size()==other.size() || own.size()+1==other.size());
            const auto& black=own.size()==other.size()?own:other;
            const auto& white=own.size()==other.size()?other:own;
            for(std::size_t i=0;valid && i<black.size();++i) {
                valid=board.place(black[i],Stone::Black);
                if(valid && i<white.size()) valid=board.place(white[i],Stone::White);
            }
        }
        if(!valid || board.checkWin()!=Stone::Empty || board.getHistory().size()==225) {
            std::cout<<"ERROR invalid position\n"<<std::flush; continue;
        }
        const auto start=std::chrono::steady_clock::now();
        const auto result=engine->think(board,ms,nullptr,options);
        const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-start).count();
#ifdef GOMOKU_NEURAL
        std::cout<<"MESSAGE neural mode="<<mode<<" loaded="<<loaded<<" state="<<result.neuralState
                 <<" top="<<result.neuralMove.x<<','<<result.neuralMove.y<<" us="<<result.neuralMicros
                 <<" picked="<<(result.neuralMove.isValid() && result.move==result.neuralMove)
                 <<" value_loaded="<<valueAdapter.net.loaded()<<" value_backend="<<backend
                 <<" value_share="<<valueShare<<" value_scale="<<options.valueScale<<" value_calls="<<result.valueCalls
                 <<" value_hits="<<result.valueCacheHits<<" value_skips="<<result.valueSkips
                 <<" value_fail="<<result.valueFailures<<" value_us="<<result.valueMicros<<'\n';
#endif
#ifdef CHALLENGER_BUILD
        std::cout<<"MESSAGE challenger profile="<<profile<<" depth_cap="<<options.maxDepth
                 <<" lmr_max="<<(options.reduceQuiet?options.reductionLimit:0)<<" threat_ms="<<options.threatMs
                 <<" reduced="<<result.reducedProbes
                 <<" verified="<<result.verifiedProbes<<" soft_stop="<<result.predictedStop
                 <<" threat_us="<<result.threatMicros<<" threat_work="<<result.threatWork
                 <<" filter="<<result.threatRestricted<<" mate_plies="<<result.provenPlies;
        if(options.rankVCFAttacks || options.captureRoot) {
            const char* vcfState=!result.vcfRan ? "skipped" : result.vcfAborted ? "aborted" :
                                 result.reason==SearchReason::VCFProof ? "proven" : "not_proven";
            std::cout<<" vcf_state="<<vcfState<<" vcf_us="<<result.vcfMicros<<" vcf_work="<<result.vcfWorkUnits
                     <<" vcf_attacks="<<result.vcfAttacksTried<<" vcf_nodes="<<result.vcfNodes;
        }
        if(options.rapfiDefense)
            std::cout<<" forced_ext="<<result.forcedExtensions<<" qvcf_replies="<<result.quiescentReplies;
        std::cout<<" layers=";
        for(const auto& layer:result.completed)
            std::cout<<layer.depth<<':'<<layer.micros<<':'<<layer.nodes<<':'<<layer.move.x<<','
                     <<layer.move.y<<':'<<layer.score<<';';
        if(options.captureRoot) {
            std::cout<<" root=";
            for(const auto& r:result.lastRoot)
                std::cout<<r.move.x<<','<<r.move.y<<':'<<r.value<<':'<<(r.upperBound?"upper":"exact")<<';';
        }
        std::cout<<'\n';
#endif
        if(result.status!=SearchStatus::Move || !result.move.isValid() || board.at(result.move)!=Stone::Empty)
            std::cout<<"ERROR engine returned no legal move\n";
        else std::cout<<"MESSAGE local "<<result.depth<<' '<<result.nodes<<' '<<elapsed<<' '
                      <<searchReasonName(result.reason)<<'\n'<<result.move.x<<','<<result.move.y<<'\n';
        std::cout<<std::flush;
    }
}
