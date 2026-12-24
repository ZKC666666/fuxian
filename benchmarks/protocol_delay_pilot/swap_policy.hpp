#pragma once
#include "cycle_probe.hpp"
#include "preview_score.hpp"
#include "swap_timing.hpp"
#include <stdexcept>

namespace swap_policy {
using namespace dmf;
using preview_score::distance;
using Pair=std::pair<int,int>;
constexpr Pair unchanged{-1,-1};

// An initial wave has two assigned targets per job. Interchanging jobs never
// swaps droplets, branch identities or their left/right input slot.
struct Wave {
    std::vector<RoutingTask> tasks;
    std::vector<UpcomingBlockage> sites;
    int size() const {return int(sites.size());}

    void exchange(Pair pair) {
        const auto [i,j]=pair;
        std::swap(sites.at(i).module,sites.at(j).module);
        for (int slot:{0,1}) {
            auto& a=tasks.at(2*i+slot);
            auto& b=tasks.at(2*j+slot);
            std::swap(a.target,b.target);
            std::swap(a.module_id,b.module_id);
        }
    }

    void validate(const DropletPositions& positions) const {
        if (tasks.size()!=2*sites.size() || tasks.size()!=positions.size())
            throw std::logic_error("incomplete first wave");
        std::set<int> modules,drops;
        for (int j=0;j<size();++j) {
            const auto& s=sites[j];
            const auto center=s.module.center();
            if (s.inputs.size()!=2 || !modules.insert(s.module.id).second)
                throw std::logic_error("invalid module reservation");
            for (int k:{0,1}) {
                const auto& t=tasks.at(2*j+k);
                if (t.operation!=tasks.at(2*j).operation || t.droplet!=s.inputs[k] ||
                    t.module_id!=s.module.id || !drops.insert(t.droplet).second ||
                    !(t.target==Point{center.x+2*k-1,center.y}))
                    throw std::logic_error("input and target mismatch");
            }
        }
    }
};

inline int slow(const DropletPositions& positions,const Wave& w,int job,int destination) {
    const auto& t=w.tasks;
    return std::max(distance(positions.at(t[2*job].droplet),t[2*destination].target),
                    distance(positions.at(t[2*job+1].droplet),t[2*destination+1].target));
}

struct Config {
    int side;
    bool review;
    int tail(const Wave& w,int j) const {
        return preview_score::expectedTail(w.sites[j].module.center(),side,review,true);
    }
};

// Units are tenths of a step. A strict reduction in the largest score is
// required. Equal pairs keep the first pair in the original operation order.
inline Pair propose(const Wave& w,const DropletPositions& pos,Config cfg) {
    std::vector<int> lengths,tails,scores;
    for (int i=0;i<w.size();++i) {
        lengths.push_back(slow(pos,w,i,i));
        tails.push_back(cfg.tail(w,i));
        scores.push_back(10*lengths.back()+tails.back());
    }
    int best=*std::max_element(scores.begin(),scores.end());
    Pair proposal=unchanged;
    for (int i=0;i<w.size();++i) for (int j=i+1;j<w.size();++j) {
        const int a=slow(pos,w,i,j),b=slow(pos,w,j,i);
        if (a+b>lengths[i]+lengths[j]) continue;
        int limit=std::max(10*a+tails[j],10*b+tails[i]);
        for (int k=0;k<w.size() && limit<best;++k)
            if (k!=i && k!=j) limit=std::max(limit,scores[k]);
        if (limit<best) {
            best=limit;
            proposal={i,j};
        }
    }
    return proposal;
}

inline int horizon(const Wave& w,const DropletPositions& pos) {
    int steps=12;
    for (int i=0;i<w.size();++i) steps=std::min(steps,slow(pos,w,i,i));
    return steps;
}

struct Forecast {
    int score=0,transfers=0,applied=0,inheritances=0,backtracks=0,searches=0,pibtSteps=0;
    std::vector<std::vector<MoveCommand>> commands;
};

inline int batchScore(const Wave& w,Config cfg,const std::vector<int>& arrival) {
    int score=0;
    for (int i=0;i<w.size();++i)
        score=std::max(score,10*std::max(arrival[2*i],arrival[2*i+1])+cfg.tail(w,i));
    return score;
}

inline int congestion(const Wave& w,const DropletPositions& pos,Config cfg,int steps) {
    std::vector<int> delay;
    std::vector<Point> now;
    for (const auto& t:w.tasks) {
        now.push_back(pos.at(t.droplet));
        delay.push_back(distance(now.back(),t.target));
    }
    auto near=[](Point a,Point b){return std::abs(a.x-b.x)<2 && std::abs(a.y-b.y)<2;};
    for (int tick=0;tick<steps;++tick) {
        const auto old=now;
        for (size_t i=0;i<now.size();++i) {
            const auto q=w.tasks[i].target;
            if (now[i].x!=q.x) now[i].x+=now[i].x<q.x?1:-1;
            else if (now[i].y!=q.y) now[i].y+=now[i].y<q.y?1:-1;
        }
        for (size_t i=0;i<now.size();++i) {
            if (old[i]==w.tasks[i].target) continue;
            for (size_t j=0;j<now.size();++j) {
                if (i==j || (!near(now[i],old[j]) && !near(now[i],now[j]))) continue;
                ++delay[i];
                break;
            }
        }
    }
    return batchScore(w,cfg,delay);
}

// Inner simulation must neither advance the live detector nor charge its
// nested timer breakdown to the live router. Wall time still includes it.
struct PreviewScope {
    cycle_probe::Hook* outer=cycle_probe::current;
    swap_timing::Stats* stats=swap_timing::active;
    explicit PreviewScope(cycle_probe::Hook& inner) {
        cycle_probe::current=&inner;
        swap_timing::active=nullptr;
    }
    ~PreviewScope() {
        cycle_probe::current=outer;
        swap_timing::active=stats;
    }
    PreviewScope(const PreviewScope&)=delete;
    PreviewScope& operator=(const PreviewScope&)=delete;
};

struct Decision {
    Pair pair=unchanged;
    bool accept=false;
    int depth=0;
    Wave base,other;
    Forecast original,alternative;
};

} // namespace swap_policy
