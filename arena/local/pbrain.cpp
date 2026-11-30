#include "ai/AIEngine.h"
#include "ai/SearchText.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {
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
    if(argc==2 && std::string(argv[1])=="--threat") {
        options.hybridTactics=true;
        options.vcfMaxAttackMoves=6;
    } else if(argc!=1) return 2;
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    int ms=60000;
    std::unique_ptr<AIEngine> engine;
    for(std::string line;std::getline(std::cin,line);) {
        if(!line.empty() && line.back()=='\r') line.pop_back();
        if(line=="END") break;
        if(line=="ABOUT") { std::cout<<"name=\"GomokuAI-local\",version=\"1\"\n"<<std::flush; continue; }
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
        if(result.status!=SearchStatus::Move || !result.move.isValid() || board.at(result.move)!=Stone::Empty)
            std::cout<<"ERROR engine returned no legal move\n";
        else std::cout<<"MESSAGE local "<<result.depth<<' '<<result.nodes<<' '<<elapsed<<' '
                      <<searchReasonName(result.reason)<<'\n'<<result.move.x<<','<<result.move.y<<'\n';
        std::cout<<std::flush;
    }
}
