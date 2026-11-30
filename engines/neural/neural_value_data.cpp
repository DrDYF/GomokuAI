// 从开发对局 receipt 生成估值样本：标签为终局结果，按行动方视角写入（黑胜且黑走 = +1）。
// 正式闸门、留出池、残局功能赛一律拒收，避免把评测局面训练进模型。
#include "Json.h"
#include "Sha256.h"
#include "Trainer.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>

namespace {
namespace fs=std::filesystem;
using neural::json::Value;

bool readText(const fs::path& p,std::string& out) {
    std::ifstream in(p,std::ios::binary);
    if(!in) return false;
    std::ostringstream ss; ss<<in.rdbuf(); out=ss.str();
    return !in.bad();
}
bool moves(const Value* v,std::vector<Point>& out) {
    if(!v || v->type!=Value::Type::Array) return false;
    out.clear();
    for(const auto& m:v->items) {
        if(m.type!=Value::Type::Array || m.items.size()!=2 || !m.items[0].isInt() || !m.items[1].isInt()) return false;
        out.emplace_back(int(m.items[0].number),int(m.items[1].number));
    }
    return true;
}
std::string historyJson(const std::vector<Point>& h) {
    std::string s="[";
    for(std::size_t i=0;i<h.size();++i) s+=(i ? ",[" : "[")+std::to_string(h[i].x)+","+std::to_string(h[i].y)+"]";
    return s+"]";
}
int usage(const char* why) {
    std::cerr<<"neural_value_data: "<<why<<"\n"
               "用法: neural_value_data --out <new-dir> --run <run-dir> [--run <run-dir> ...]\n";
    return 2;
}
}

int main(int argc,char** argv) {
    fs::path out;
    std::vector<fs::path> runs;
    for(int i=1;i<argc;i+=2) {
        if(i+1>=argc) return usage("参数缺少取值");
        const std::string key=argv[i];
        if(key=="--out") out=fs::u8path(argv[i+1]);
        else if(key=="--run") runs.push_back(fs::u8path(argv[i+1]));
        else return usage("未知参数");
    }
    if(out.empty() || runs.empty()) return usage("必须给出 --out 与至少一个 --run");
    std::error_code ec;
    if(fs::exists(out,ec) || ec) return usage("输出目录已存在");
    std::string rows, sources="[";
    std::set<std::string> seen;
    std::size_t count=0, games=0, skippedGames=0, duplicates=0;
    for(std::size_t r=0;r<runs.size();++r) {
        const fs::path dir=runs[r];
        if(fs::exists(dir/"gate-contract.json") || fs::exists(dir/"pool-manifest.json")) {
            std::cerr<<"拒绝正式闸门或留出池目录："<<dir.u8string()<<"\n";
            return 1;
        }
        std::string text, error;
        Value manifest;
        if(!readText(dir/"manifest.json",text) || !neural::json::parse(text,manifest,error)) {
            std::cerr<<"manifest.json 无法读取："<<dir.u8string()<<" "<<error<<"\n";
            return 1;
        }
        const auto* source=manifest.get("openings_source");
        if(source && source->type==Value::Type::String && source->text=="builtin:endgame") {
            std::cerr<<"拒绝残局功能赛："<<dir.u8string()<<"\n";
            return 1;
        }
        const auto* schedule=manifest.get("schedule");
        if(!schedule || schedule->type!=Value::Type::Array) { std::cerr<<"缺少 schedule\n"; return 1; }
        sources+=(r ? ", {" : "{")+std::string("\"path\": ")+neural::json::quote(fs::absolute(dir).u8string())+
            ", \"manifest_sha256\": "+neural::json::quote(neural::sha256Hex(text))+"}";
        for(std::size_t g=0;g<schedule->items.size();++g) {
            char name[32];
            std::snprintf(name,sizeof(name),"game-%04zu",g+1);
            Value receipt;
            std::vector<Point> opening, history;
            const Value* status=nullptr;
            if(!readText(dir/name/"receipt.json",text) || !neural::json::parse(text,receipt,error) ||
               !moves(schedule->items[g].get("moves"),opening) || !moves(receipt.get("history"),history) ||
               !(status=receipt.get("status")) || status->type!=Value::Type::String ||
               status->text!="played") { ++skippedGames; continue; }
            const auto* result=receipt.get("result");
            if(!result || result->type!=Value::Type::String ||
               (result->text!="black" && result->text!="white" && result->text!="draw") ||
               history.size()<opening.size() || !std::equal(opening.begin(),opening.end(),history.begin())) {
                ++skippedGames; continue;
            }
            ++games;
            const double black=result->text=="black" ? 1 : result->text=="white" ? -1 : 0;
            // 从开局后第一个引擎落子前开始，到终局前一手；成五后的盘面没有行动方价值。
            for(std::size_t n=std::max<std::size_t>(3,opening.size());n<history.size();++n) {
                const std::vector<Point> prefix(history.begin(),history.begin()+n);
                Board board;
                if(!neural::replay(prefix,board)) break;
                const bool blackToMove=board.getCurrentPlayer()==Stone::Black;
                const std::string h=historyJson(prefix);
                if(!seen.insert(h).second) { ++duplicates; continue; }
                rows+="{\"history\": "+h+", \"family\": "+neural::json::quote(neural::familyKey(prefix))+
                      ", \"side\": \""+(blackToMove ? "black" : "white")+"\", \"value\": "+
                      neural::json::number(blackToMove ? black : -black)+
                      ", \"origin\": {\"source\": "+std::to_string(r)+", \"game\": "+std::to_string(g+1)+"}}\n";
                ++count;
            }
        }
    }
    sources+="]";
    if(!count) { std::cerr<<"没有可用样本\n"; return 1; }
    if(!fs::create_directories(out,ec) || ec) { std::cerr<<"无法新建输出目录\n"; return 1; }
    const std::string manifestText="{\n  \"schema\": 1,\n  \"kind\": \"gomoku-value-dataset\",\n  \"count\": "+
        std::to_string(count)+",\n  \"games\": "+std::to_string(games)+",\n  \"skipped_games\": "+
        std::to_string(skippedGames)+",\n  \"duplicate_positions\": "+std::to_string(duplicates)+
        ",\n  \"label\": \"final result, side-to-move perspective\",\n  \"samples_sha256\": "+
        neural::json::quote(neural::sha256Hex(rows))+",\n  \"sources\": "+sources+"\n}\n";
    std::ofstream(out/"samples.jsonl",std::ios::binary)<<rows;
    std::ofstream(out/"dataset.json",std::ios::binary)<<manifestText;
    std::cout<<"samples="<<count<<" games="<<games<<" skipped_games="<<skippedGames
             <<" duplicates="<<duplicates<<"\n";
    return 0;
}
