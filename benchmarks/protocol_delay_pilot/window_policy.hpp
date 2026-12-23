#pragma once
#include "preview_score.hpp"

namespace window_policy {
using namespace preview_score;
constexpr int depth=12;
constexpr int threshold=2;

inline int margin(const Decision& d) {
    int first=10000,second=10000;
    for (const auto& m:d.shortlist) {
        int cost=std::get<0>(d.score(m));
        if (cost<first) std::swap(first,cost);
        second=std::min(second,cost);
    }
    return second-first;
}

inline auto rank(const Decision& d,const VirtualModule& m,int loss) {
    const auto [slow,offset,id]=d.score(m);
    return std::make_tuple(slow+loss,slow,offset,id);
}

struct Online {
    char method;
    Selector simple;
    int triggered=0,changed=0;
    Online(char m,int side,bool review):method(m),simple{m=='D'?'D':'B',side,review} {}

    VirtualModule operator()(const Decision& d,const DropletPositions& all,
                             const std::vector<RoutingTask>& issued,
                             const std::vector<VirtualModule>& blocks) {
        auto base=simple(d,all,issued,blocks);
        if (method!='G' && method!='H') return base;
        if (simple.review && d.name.find("check_")!=0) return base;
        if (d.shortlist.size()<2 || (method=='G' && margin(d)>threshold)) return base;
        ++triggered;
        const auto scene=snapshot(simple.side,d,all,issued,blocks,*site_probe::timer);
        auto chosen=base;
        std::optional<decltype(rank(d,base,0))> best;
        for (const auto& m:d.shortlist) {
            const auto value=rank(d,m,scene.lostProgress(m.center(),depth));
            if (!best || value<*best) {
                best=value;
                chosen=m;
            }
        }
        changed+=chosen.id!=base.id;
        return chosen;
    }
};
} // namespace window_policy
