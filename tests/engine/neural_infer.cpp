#include "PolicyNet.h"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using Net=neural::PolicyNet;
using Scores=std::array<float,Net::Cells>;

void require(bool ok,const char* msg) {
    if(!ok) throw std::runtime_error(msg);
}

std::string fixture() {
    // 两个非中心卷积核串联，能区分卷积翻转、坐标转置和错误的扩张间距。
    constexpr int weights=8*5*25+8+8*8*9+8+8+1;
    std::string bytes="GMPOL001"+std::string(4*weights,'\0');
    auto put=[&](int index,float value) {
        std::uint32_t bits;
        std::memcpy(&bits,&value,sizeof(bits));
        for(int i=0;i<4;++i) bytes[8+4*index+i]=static_cast<char>((bits>>(8*i))&255);
    };
    put(4*5+3,2.0f);
    put(1000,-1.0f);
    put(1008+2*3,3.0f);
    put(1584,-.5f);
    put(1592,2.0f);
    for(int i=1;i<=4;++i) {
        put((i*5+i)*25+12,1.0f);
        put(1008+(i*8+i)*9+4,1.0f);
        put(1592+i,float(2*i+1));
    }
    put(1600,-.25f);
    return bytes;
}

bool read(Net& n,const std::string& bytes) {
    std::istringstream in(bytes,std::ios::in|std::ios::binary);
    return n.load(in);
}

void verifyBoard(const Net& net,const Board& b) {
    Scores a{};
    const Stone s=b.getCurrentPlayer();
    require(net.infer(b,s,a,Net::Clock::time_point::max()),"合法推理失败");
    for(int y=0;y<15;++y) for(int x=0;x<15;++x) {
        Point q{x,y},sample{x-1,y+4};
        float v=8.75f+(s==Stone::Black ? 7.f : 0.f);
        if(b.at(q)!=Stone::Empty && b.at(q)!=s) v+=3.f;
        if(b.getLastMove()==q) v+=5.f;
        if(x>=2 && y<=12 && sample.isValid() && b.at(sample)==s) v+=5.f;
        require(a[y*15+x]==v,"坐标、棋色、卷积或盘外补零不符");
    }
}

void test() {
    Net n;
    Board b;
    const auto file=fixture();
    require(read(n,file),"无法加载有效夹具");
    verifyBoard(n,b);
    for(Point q:{Point{1,4},{12,11},{14,14},{3,8}}) {
        require(b.place(q,b.getCurrentPlayer()),"夹具落子失败");
        verifyBoard(n,b);
    }
    Scores a,original;
    a.fill(17.f); original=a;
    std::atomic<bool> cancel{true};
    require(!n.infer(b,b.getCurrentPlayer(),a,Net::Clock::time_point::max(),&cancel) && a==original,"取消发布了输出");
    require(!n.infer(b,b.getCurrentPlayer(),a,Net::Clock::now()) && a==original,"超时发布了输出");
    auto corrupt=file;
    corrupt[9]=char(255); corrupt[10]=char(255); corrupt[11]=char(127);
    auto overflow=file;
    overflow[8]=char(255); overflow[9]=char(255); overflow[10]=char(127); overflow[11]=char(127);
    auto wrongMagic=file; wrongMagic[0]='?';
    for(const auto& bad:{file+"!",file.substr(0,file.size()-1),corrupt,overflow,wrongMagic}) {
        require(read(n,file) && !read(n,bad),"错误模型校验未生效");
        require(!n.infer(b,b.getCurrentPlayer(),a,Net::Clock::time_point::max()) && a==original,"错误模型留下可执行状态");
    }
}

bool coord(std::string_view token,Point& p) {
    const auto mid=token.find(',');
    if(mid==std::string_view::npos) return false;
    const auto first=token.data(),last=first+token.size();
    auto x=std::from_chars(first,first+mid,p.x);
    auto y=std::from_chars(first+mid+1,last,p.y);
    return x.ec==std::errc{} && x.ptr==first+mid && y.ec==std::errc{} && y.ptr==last && p.isValid();
}
}

int main(int argc,char** argv) {
    try {
        if(argc==2 && std::string_view(argv[1])=="--self-test") { test(); return 0; }
        require(argc>=2,"用法：neural_infer 权重 [x,y ...]");
        Net n;
        require(n.load(argv[1]),"无效权重文件");
        Board b;
        for(int i=2;i<argc;++i) {
            Point p;
            require(coord(argv[i],p) && b.checkWin()==Stone::Empty && b.place(p,b.getCurrentPlayer()),"无效棋谱");
        }
        Scores a;
        require(n.infer(b,b.getCurrentPlayer(),a,Net::Clock::time_point::max()),"推理失败");
        std::cout<<std::setprecision(std::numeric_limits<float>::max_digits10)<<'[';
        for(std::size_t i=0;i<a.size();++i) std::cout<<(i ? "," : "")<<a[i];
        std::cout<<"]\n";
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
