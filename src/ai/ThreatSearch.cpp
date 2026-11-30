#include "ThreatSearch.h"
#include <algorithm>

namespace {
constexpr int Side=BoardConst::SIZE;
constexpr int Cells=Side*Side;
Point point(int id) { return {id%Side,id/Side}; }
int idx(Point p) { return p.y*Side+p.x; }
Stone other(Stone s) { return s==Stone::Black ? Stone::White : Stone::Black; }
int first(const MoveMask& mask) {
    for(int i=0;i<Cells;++i) if(mask.test(i)) return i;
    return -1;
}

// 单个五格窗口恰有三颗同色棋时，两个空点互为造四点和成五点。
using Launches=std::array<MoveMask,Cells>;
Launches launches(const Board& b,Stone color) {
    Launches result{};
    for(int d=0;d<4;++d) for(const auto& line:vcf_detail::Lines[d]) {
        if(line.length<5) continue;
        unsigned own=0,opponent=0;
        for(int i=0;i<line.length;++i) {
            const auto s=b.at({line.x+i*line.dx,line.y+i*line.dy});
            if(s==color) own|=1u<<i;
            else if(s!=Stone::Empty) opponent|=1u<<i;
        }
        if(!own) continue;
        for(int i=0;i+5<=line.length;++i) {
            const auto stones=(own>>i)&31u;
            if(((opponent>>i)&31u) || std::bitset<5>(stones).count()!=3) continue;
            int a=-1,b=-1;
            for(int j=0;j<5;++j) if(!(stones&(1u<<j))) {
                const int id=(line.y+(i+j)*line.dy)*Side+line.x+(i+j)*line.dx;
                if(a<0) a=id;
                else b=id;
            }
            result[a].set(b);
            result[b].set(a);
        }
    }
    return result;
}

struct Forks { bool found=false; MoveMask defense; };
Forks againstForks(const Launches& attack) {
    Forks f;
    for(int i=0;i<Cells;++i) {
        const auto n=attack[i].count();
        if(n<2) continue;
        // 一手必须化解每个双胜点来源；三端以上只能抢先占掉发起点。
        MoveMask blocks;
        if(n==2) blocks=attack[i];
        blocks.set(i);
        f.defense=f.found ? f.defense&blocks : blocks;
        f.found=true;
    }
    return f;
}

void addCounters(Forks& f,const Launches& counter) {
    for(int i=0;i<Cells;++i) if(counter[i].any()) f.defense.set(i);
}

class Placement {
public:
    Placement(Board& b,vcf_detail::WinningPoints& points,Point p,Stone color)
        :b_(b),points_(points),p_(p),color_(color),ok_(b.place(p,color)) {
        if(ok_) points_.update(p_,color_,true);
    }
    ~Placement() {
        if(ok_) {
            points_.update(p_,color_,false);
            b_.undo();
        }
    }
    Placement(const Placement&)=delete;
    Placement& operator=(const Placement&)=delete;
    explicit operator bool() const { return ok_; }
private:
    Board& b_;
    vcf_detail::WinningPoints& points_;
    Point p_;
    Stone color_;
    bool ok_;
};
}

bool ThreatSearch::tick() {
    if(result_.work>=workLimit_ || Clock::now()>=deadline_ || (cancel_ && cancel_->load())) return false;
    ++result_.work;
    return true;
}

int ThreatSearch::afterAttack(Board& b,vcf_detail::WinningPoints& points,Stone attacker,int attacks) {
    if(b.checkWin()==attacker) return 1;
    if(attacks<2) return 0;
    const Stone defender=other(attacker);
    if(points.find(defender).any()) return 0;
    const auto win=points.find(attacker);
    if(win.count()>=2) return 3;
    if(win.any()) {
        const Placement reply(b,points,point(first(win)),defender);
        Point continuation;
        const int n=reply ? prove(b,points,attacker,attacks-1,continuation) : 0;
        return n ? n+2 : 0;
    }
    if(attacks<3) return 0;
    auto f=againstForks(launches(b,attacker));
    if(!f.found) return 0;
    addCounters(f,launches(b,defender));
    // 未列出的合法防守既不能阻止全部双胜点着，也不能反冲四。
    // 因此可由一条三半手的线覆盖；已列出的防守必须分别证成。
    int longest=5;
    for(int i=0;i<Cells;++i) if(f.defense.test(i)) {
        if(!tick()) return 0;
        const Placement reply(b,points,point(i),defender);
        if(!reply) return 0;
        Point continuation;
        const int n=prove(b,points,attacker,attacks-1,continuation);
        if(!n) return 0;
        longest=std::max(longest,n+2);
    }
    return longest;
}

int ThreatSearch::prove(Board& b,vcf_detail::WinningPoints& points,Stone attacker,int attacks,Point& best) {
    if(attacks<=0 || !tick() || b.checkWin()!=Stone::Empty) return 0;
    ++result_.nodes;
    const auto own=points.find(attacker);
    if(own.any()) {
        best=point(first(own));
        return 1;
    }
    if(attacks<2) return 0;
    const auto their=points.find(other(attacker));
    if(their.count()>1) return 0;
    std::vector<ScoredMove> candidates;
    if(their.any()) {
        candidates.push_back({point(first(their)),0});
    } else {
        const int side=attacker==Stone::Black ? 0 : 1;
        b.forEachCandidate([&](Point p) {
            const auto a=eval_.analyzeMove(b,p)[side];
            if(a.fours || (attacks>=3 && a.threes))
                candidates.push_back({p,a.score,a.fours ? 0 : 1});
        });
        std::stable_sort(candidates.begin(),candidates.end());
    }
    for(const auto& a:candidates) {
        if(!tick()) return 0;
        const Placement move(b,points,a.move,attacker);
        if(!move) continue;
        if(const int n=afterAttack(b,points,attacker,attacks)) {
            best=a.move;
            return n;
        }
    }
    return 0;
}

ThreatResult ThreatSearch::run(const Board& source,Stone attacker,int attacks,int work,
                               Clock::time_point deadline,const std::atomic<bool>* cancel,bool attack,bool defense) {
    result_={};
    deadline_=deadline;
    cancel_=cancel;
    workLimit_=work;
    if(source.checkWin()!=Stone::Empty || attacker==Stone::Empty || !tick()) return result_;
    Board b=source;
    vcf_detail::WinningPoints points(b);
    // 先交付可严格证明的根部排除项；即使后续主动证明超时，也不丢这些事实。
    if(defense && points.find(attacker).none() && points.find(other(attacker)).none()) {
        auto f=againstForks(launches(b,other(attacker)));
        if(f.found) {
            addCounters(f,launches(b,attacker));
            if(Clock::now()<deadline_ && !(cancel_ && cancel_->load()))
                result_.defenses=f.defense;
        }
    }
    if(attack) result_.matePlies=prove(b,points,attacker,std::clamp(attacks,0,12),result_.win);
    if(Clock::now()>=deadline_ || (cancel_ && cancel_->load())) {
        result_.win={};
        result_.matePlies=0;
    }
    if(cancel_ && cancel_->load()) result_.defenses.reset();
    return result_;
}
