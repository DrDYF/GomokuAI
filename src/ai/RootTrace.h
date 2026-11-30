#pragma once
#include "core/Types.h"
#include <optional>
#include <utility>
#include <vector>

struct RootTraceVisit {
    Point move;
    int alpha,beta;
    bool scout,researched=false;
    std::optional<int> narrow,value;

    const char* bound() const {
        if(!value) return "unfinished";
        if(*value<=alpha) return "upper";
        if((scout && !researched) || *value>=beta) return "lower";
        return "exact";
    }
};

struct RootTraceLayer {
    int depth=0;
    std::vector<Point> order;
    std::vector<RootTraceVisit> visits;

    void clear() {
        depth=0; order.clear(); visits.clear();
    }
};

// 只保留可交付的最后完整层和被中断的一层，不在搜索计时区内写日志。
struct RootTrace {
    RootTraceLayer last,pending;

    void reset() { last.clear(); pending.clear(); }
    void begin(int depth,const std::vector<Point>& moves) {
        pending.depth=depth;
        pending.order=moves;
        pending.visits.clear();
        pending.visits.reserve(moves.size());
    }
    void enter(Point move,int alpha,int beta,bool scout) {
        pending.visits.push_back({move,alpha,beta,scout,false,{},{}});
    }
    void scouted(int score,bool researched) {
        auto& v=pending.visits.back();
        v.narrow=score; v.researched=researched;
    }
    void returned(int score) { pending.visits.back().value=score; }
    void commit() {
        std::swap(last,pending);
        pending.clear();
    }
};
