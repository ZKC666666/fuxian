#pragma once
#include "conflict_hook.hpp"
#include "priority_score.hpp"
#include <algorithm>
#include <optional>

namespace conflict {
using namespace dmf;
enum class Mode { Baseline, Census, Replay, Distance, Risk, Fixed, RiskPrefix };

struct Event {
    int step, first, second;
    Point from1, from2, preferred1, preferred2, fallback1, fallback2;
    priority_check::Score a{}, b{};
    int byDistance() const { return (a.distance>b.distance)-(a.distance<b.distance); }
    int byRisk() const { return (a.risk-b.risk>1e-10)-(b.risk-a.risk>1e-10); }
};

// Keep the legal candidate order, including wait. No third party can be
// displaced. At separation 2, an occupied destination cannot be a candidate.
inline std::optional<Event> alternate(int step, const std::vector<PibtAgent>& agents,
        const DropletGeometry& geometry, const std::vector<Point>& assigned, size_t i, size_t j) {
    const auto& a=agents[i];
    const auto& b=agents[j];
    const auto x=a.candidates.front().destination, y=b.candidates.front().destination;
    if (x==a.current || y==b.current || geometry.separated(x,y) ||
        !(assigned[i]==x) || assigned[j]==y) return std::nullopt;
    auto allowed=[&](const PibtAgent& agent) {
        PibtAgent copy{agent.droplet,agent.current,{}};
        for (auto c:agent.candidates) {
            if (c.occupant) throw std::logic_error("unexpected occupied candidate");
            bool safe=true;
            for (size_t k=0;k<assigned.size();++k) {
                if (k!=i && k!=j && !geometry.separated(c.destination,assigned[k])) {
                    safe=false;
                    break;
                }
            }
            if (safe) copy.candidates.push_back(c);
        }
        return copy;
    };
    const auto first=allowed(a), second=allowed(b);
    const auto forward=assignPibtStep({first,second},geometry);
    if (!forward.complete || !(forward.destinations[0]==x) ||
        !(forward.destinations[1]==assigned[j])) return std::nullopt;
    const auto reverse=assignPibtStep({second,first},geometry);
    if (!reverse.complete || !(reverse.destinations[0]==y)) return std::nullopt;
    return Event{step,a.droplet,b.droplet,a.current,b.current,x,y,
                 reverse.destinations[1],assigned[j]};
}

struct Trial {
    Mode mode;
    int step=0, choices=0, swaps=0;
    Event target{};
    std::vector<Event> events;
    std::vector<long long> times;
    int swapLimit=0;
    Hook afterAssignment;

    Hook bind(bool review,int edge,const Router& router,const DropletPositions& positions,
              const DynamicDag& dag,const UpperLayer& upper,const impact::Timeline& log) {
        if (mode==Mode::Baseline) return afterAssignment;
        return [&,this,review,edge](const auto& agents,const auto& geometry,PibtAssignment& assigned) {
            if (mode==Mode::Replay && step!=target.step) return;
            if (mode==Mode::RiskPrefix && swaps>=swapLimit) return;
            std::map<int,priority_check::Score> scores;
            const auto& tasks=StallObserver::liveTasks(router);
            for (size_t i=0;i<agents.size();++i) {
                for (size_t j=i+1;j<agents.size();++j) {
                    if (mode==Mode::Replay && (agents[i].droplet!=target.first ||
                                               agents[j].droplet!=target.second)) continue;
                    auto event=alternate(step,agents,geometry,assigned.destinations,i,j);
                    if (!event) continue;
                    ++choices;
                    auto& e=*event;
                    bool change=true;
                    if (mode==Mode::Distance) {
                        change=priority_check::distance(e.from1,tasks.at(e.first).target) <
                               priority_check::distance(e.from2,tasks.at(e.second).target);
                    } else if (mode!=Mode::Replay) {
                        if (scores.empty())
                            scores=priority_check::estimate(step,review,edge,tasks,positions,dag,upper,log);
                        e.a=scores.at(e.first);
                        e.b=scores.at(e.second);
                        if (mode==Mode::Census) {
                            events.push_back(e);
                            continue;
                        }
                        change=mode==Mode::Fixed ? e.b.fixed-e.a.fixed>1e-10 : e.byRisk()<0;
                    }
                    if (change) {
                        if (mode==Mode::RiskPrefix) events.push_back(e);
                        assigned.destinations[i]=e.fallback1;
                        assigned.destinations[j]=e.preferred2;
                        ++swaps;
                    }
                    return;
                }
            }
        };
    }
};
} // namespace conflict
