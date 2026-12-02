#include "IncrementalValue.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace neural {
IncrementalValue::IncrementalValue(const ValueNet& net) {
    if(!net.loaded()) throw std::invalid_argument("估值权重尚未加载");
    const auto& p=net.params();
    for(int o=0;o<8;++o) {
        b1_[o]=p[PolicyNet::B1+o]; b2_[o]=p[PolicyNet::B2+o]; head_[o]=p[PolicyNet::W3+o];
        for(int c=0;c<5;++c) for(int k=0;k<25;++k) firstWeights_[c][k][o]=p[(o*5+c)*25+k];
        for(int c=0;c<8;++c) for(int k=0;k<9;++k) secondWeights_[k][c][o]=p[PolicyNet::W2+(o*8+c)*9+k];
    }
    bias_=p[PolicyNet::B3];
}

bool IncrementalValue::evaluate(const Board& b,Stone side,float& out) {
    if(side!=b.getCurrentPlayer() || b.checkWin()!=Stone::Empty || b.getHistory().size()==N*N) return false;
    State& s=sides_[side==Stone::White];
    constexpr unsigned all=(1u<<N)-1;
    std::array<unsigned,N> first{},second{};
    const Point last=b.getLastMove();
    for(int y=0;y<N;++y) {
        unsigned changed=0;
        for(int x=0;x<N;++x) {
            Point pt{x,y};
            const Stone piece=b.at(pt);
            const unsigned char v=(piece==Stone::Empty?0:piece==side?1:2) | (pt==last?4:0);
            auto& old=s.cells[(y+2)*Pad+x+2];
            if(old!=v) { old=v; changed|=1u<<x; }
        }
        // 从实际输入比对，跳过推理的节点、撤子、换分支都无需维护额外的搜索栈。
        if(changed) {
            const unsigned strip=(changed|(changed<<1)|(changed>>1)|(changed<<2)|(changed>>2))&all;
            for(int j=std::max(0,y-2);j<=std::min(N-1,y+2);++j) first[j]|=strip;
        }
    }
    if(!s.valid) { first.fill(all); second.fill(all); }
    for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
        if(!(first[y]&(1u<<x))) continue;
        Lanes a=b1_;
        // 保留原卷积的平面、核、加法顺序；只跳过零输入。外部两圈是零填充。
        for(int c=0;c<3;++c) for(int ky=0;ky<5;++ky) for(int kx=0;kx<5;++kx) {
            if(!(s.cells[(y+ky)*Pad+x+kx]&(1u<<c))) continue;
            const auto& w=firstWeights_[c][ky*5+kx];
            for(int o=0;o<8;++o) a[o]+=w[o];
        }
        // 冻结编码从第 3 或第 4 平面填到末尾：黑方两面均为 1，白方仅末面为 1。
        for(int c=side==Stone::Black?3:4;c<5;++c)
          for(int ky=std::max(0,2-y);ky<std::min(5,N+2-y);++ky)
            for(int kx=std::max(0,2-x);kx<std::min(5,N+2-x);++kx) {
                const auto& w=firstWeights_[c][ky*5+kx];
                for(int o=0;o<8;++o) a[o]+=w[o];
            }
        for(float& f:a) f=std::max(0.f,f);
        auto& old=s.first[(y+2)*Pad+x+2];
        if(old==a) continue;
        old=a;
        const unsigned strip=((1u<<x)|((1u<<x)>>2)|((1u<<x)<<2))&all;
        for(int j=y-2;j<=y+2;j+=2) if(j>=0 && j<N) second[j]|=strip;
    }
    for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
        if(!(second[y]&(1u<<x))) continue;
        Lanes a=b2_;
        for(int c=0;c<8;++c) for(int ky=0;ky<3;++ky) for(int kx=0;kx<3;++kx) {
            const float f=s.first[(y+2*ky)*Pad+x+2*kx][c];
            const auto& w=secondWeights_[ky*3+kx][c];
            for(int o=0;o<8;++o) a[o]+=f*w[o];
        }
        float z=bias_;
        for(int o=0;o<8;++o) z+=head_[o]*std::max(0.f,a[o]);
        s.logits[y*N+x]=z;
    }
    s.valid=true;
    double sum=0;
    for(float z:s.logits) sum+=z;
    out=float(std::tanh(sum/(N*N)));
    return std::isfinite(out);
}
}
