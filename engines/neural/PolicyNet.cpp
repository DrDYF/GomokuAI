#include "PolicyNet.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>

namespace neural {
namespace {
constexpr int N=BoardConst::SIZE, Cells=N*N;
static_assert(N==15 && sizeof(float)==4 && std::numeric_limits<float>::is_iec559);

bool stopped(PolicyNet::Clock::time_point deadline,const std::atomic<bool>* cancel) {
    return (cancel && cancel->load(std::memory_order_relaxed)) || PolicyNet::Clock::now()>=deadline;
}

template<int In,int Kernel,int Dilation>
bool conv(const float* input,const float* w,const float* bias,float* output,
          PolicyNet::Clock::time_point deadline,const std::atomic<bool>* cancel) {
    for(int o=0;o<8;++o) {
        float* dst=output+o*Cells;
        std::fill_n(dst,Cells,bias[o]);
        for(int c=0;c<In;++c) {
            if(stopped(deadline,cancel)) return false;
            const float* plane=input+c*Cells;
            for(int ky=0;ky<Kernel;++ky) for(int kx=0;kx<Kernel;++kx) {
                const int dy=(ky-Kernel/2)*Dilation, dx=(kx-Kernel/2)*Dilation;
                const int left=std::max(0,-dx), right=std::min(N,N-dx);
                const float weight=w[((o*In+c)*Kernel+ky)*Kernel+kx];
                // 只累加有输入的区间，盘外零填充不能误读为相邻行的棋子。
                for(int y=std::max(0,-dy);y<std::min(N,N-dy);++y) {
                    for(int x=left;x<right;++x) dst[y*N+x]+=weight*plane[(y+dy)*N+x+dx];
                }
            }
        }
        for(int i=0;i<Cells;++i) {
            if(!std::isfinite(dst[i])) return false;
            dst[i]=std::max(0.0f,dst[i]);
        }
    }
    return !stopped(deadline,cancel);
}

template<int In,int Out,int Area>
bool bounded(const float* weights,const float* biases,const std::array<double,In>& in,std::array<double,Out>& out) {
    for(int o=0;o<Out;++o) {
        double bound=std::abs(static_cast<double>(biases[o]));
        for(int c=0;c<In;++c) for(int k=0;k<Area;++k)
            bound+=std::abs(static_cast<double>(weights[(o*In+c)*Area+k]))*in[c];
        // 非法文件即使没有 NaN 也可能在逐层累加时溢出；这一上界与棋盘无关。
        if(bound>std::numeric_limits<float>::max()/2.0) return false;
        out[o]=bound;
    }
    return true;
}
}

bool PolicyNet::load(const std::string& path) {
    std::ifstream file(path,std::ios::binary);
    return load(file);
}

bool PolicyNet::load(std::istream& bytes) {
    valid_=false;
    Params loaded;
    if(!parse(bytes,loaded)) return false;
    params_=loaded;
    valid_=true;
    return true;
}

bool PolicyNet::parse(std::istream& bytes,Params& out) {
    return parseBlob(bytes,"GMPOL001",out);
}

bool PolicyNet::parseBlob(std::istream& bytes,const char* expected,Params& out) {
    char magic[8];
    if(!bytes.read(magic,sizeof(magic)) || std::memcmp(magic,expected,sizeof(magic))!=0) return false;
    std::array<unsigned char,4*ParamCount> data;
    if(!bytes.read(reinterpret_cast<char*>(data.data()),data.size()) ||
       bytes.peek()!=std::char_traits<char>::eof() || bytes.bad()) return false;
    Params params;
    for(std::size_t i=0;i<params.size();++i) {
        const auto* p=data.data()+4*i;
        const std::uint32_t bits=std::uint32_t(p[0]) | (std::uint32_t(p[1])<<8) |
            (std::uint32_t(p[2])<<16) | (std::uint32_t(p[3])<<24);
        std::memcpy(&params[i],&bits,sizeof(bits));
    }
    if(!acceptable(params)) return false;
    out=params;
    return true;
}

bool PolicyNet::acceptable(const Params& params) {
    for(float v:params) if(!std::isfinite(v)) return false;
    const float* p=params.data();
    std::array<double,8> first,second;
    std::array<double,1> head;
    return bounded<5,8,25>(p,p+B1,{1.,1.,1.,1.,1.},first) &&
           bounded<8,8,9>(p+W2,p+B2,first,second) &&
           bounded<8,1,1>(p+W3,p+B3,second,head);
}

bool PolicyNet::write(const std::filesystem::path& path,const Params& params) {
    return writeBlob(path,"GMPOL001",params);
}

bool PolicyNet::writeBlob(const std::filesystem::path& path,const char* magic,const Params& params) {
    if(!acceptable(params)) return false;
    std::error_code ec;
    if(std::filesystem::exists(path,ec) || ec) return false;
    std::string blob(magic,8);
    for(float v:params) {
        std::uint32_t bits;
        std::memcpy(&bits,&v,sizeof(bits));
        for(int i=0;i<4;++i) blob.push_back(static_cast<char>((bits>>(8*i))&255));
    }
    std::ofstream file(path,std::ios::binary);
    file.write(blob.data(),static_cast<std::streamsize>(blob.size()));
    file.close();
    return static_cast<bool>(file);
}

bool PolicyNet::encode(const Board& board,Stone side,Input& input) {
    if(side!=board.getCurrentPlayer() || board.checkWin()!=Stone::Empty ||
       board.getHistory().size()>=static_cast<std::size_t>(Cells)) return false;
    input.fill(0.0f);
    for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
        const auto s=board.at({x,y});
        if(s!=Stone::Empty) input[(s==side ? 0 : Cells)+y*N+x]=1.0f;
    }
    const Point last=board.getLastMove();
    if(last.isValid()) input[2*Cells+last.y*N+last.x]=1.0f;
    std::fill(input.begin()+(side==Stone::Black ? 3 : 4)*Cells,input.end(),1.0f);
    return true;
}

bool PolicyNet::forward(const Params& params,const Input& input,Activations& act,Logits& logits,
                        Clock::time_point deadline,const std::atomic<bool>* cancel) {
    const float* p=params.data();
    if(!conv<5,5,1>(input.data(),p+W1,p+B1,act.first.data(),deadline,cancel) ||
       !conv<8,3,2>(act.first.data(),p+W2,p+B2,act.second.data(),deadline,cancel)) return false;
    Logits result;
    for(int i=0;i<Cells;++i) {
        float v=p[B3];
        for(int c=0;c<8;++c) v+=p[W3+c]*act.second[c*Cells+i];
        if(!std::isfinite(v)) return false;
        result[i]=v;
    }
    if(stopped(deadline,cancel)) return false;
    logits=result;
    return true;
}

bool PolicyNet::infer(const Board& board,Stone side,Logits& logits,
                      Clock::time_point deadline,const std::atomic<bool>* cancel) const {
    if(!valid_ || stopped(deadline,cancel)) return false;
    Input input;
    if(!encode(board,side,input)) return false;
    // 两层激活约 14 KB，留在栈上与旧实现一致，不引入每手堆分配。
    Activations act;
    return forward(params_,input,act,logits,deadline,cancel);
}
}
