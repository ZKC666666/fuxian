#pragma once
#include "cycle_probe.hpp"
#include "stall_observer.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <tuple>

namespace cycle_recovery {
using namespace dmf;
constexpr int maxPeriod=12;
inline int distance(Point a,Point b) {
    return std::max(std::abs(a.x-b.x),std::abs(a.y-b.y));
}

template<int Limit>
struct PeriodHistory {
    std::array<Point,2*Limit> cells{};
    int last=0,operation=0,size=0;

    void record(int tick,int op,Point point) {
        if (tick!=last+1 || operation!=op) size=0;
        last=tick;
        operation=op;
        if (size==int(cells.size())) {
            std::move(cells.begin()+1,cells.end(),cells.begin());
            --size;
        }
        cells[size++]=point;
    }

    bool repeats(int period) const {
        if (size<2*period) return false;
        const auto end=cells.begin()+size;
        return std::equal(end-2*period,end-period,end-period);
    }

    bool moving(int period) const {
        for (int i=size-period;i<size-1;++i)
            if (!(cells[i]==cells[size-1])) return true;
        return false;
    }
};

using History=PeriodHistory<maxPeriod>;

struct Group {
    int period;
    std::vector<int> ids;
};

// A nearby group needs both actual motion and distinct destinations.
template<class Position,class Moving>
inline Group nearby(std::vector<int>& ids,int period,const std::map<int,RoutingTask>& tasks,
                    Position position,Moving moving) {
    if (ids.size()<2) return {};
    std::sort(ids.begin(),ids.end());
    for (int seed:ids) {
        if (!moving(seed)) continue;
        std::vector<int> connected{seed};
        for (size_t i=0;i<connected.size();++i) {
            for (int id:ids) if (distance(position(connected[i]),position(id))<=3 &&
                    std::find(connected.begin(),connected.end(),id)==connected.end())
                connected.push_back(id);
        }
        const auto target=tasks.at(seed).target;
        if (std::any_of(connected.begin(),connected.end(),[&](int id){return !(tasks.at(id).target==target);})) {
            std::sort(connected.begin(),connected.end());
            return {period,connected};
        }
    }
    return {};
}

template<int Limit>
class PeriodDetector {
    std::map<int,PeriodHistory<Limit>> history;
public:
    void reset(){history.clear();}

    Group detect(int tick,const std::vector<PibtAgent>& agents,const std::map<int,RoutingTask>& tasks) {
        std::vector<int> active;
        for (const auto& a:agents) {
            auto& h=history[a.droplet];
            h.record(tick,tasks.at(a.droplet).operation,a.current);
            if (h.size>=4) active.push_back(a.droplet);
        }
        for (int p=2;p<=Limit;++p) {
            std::vector<int> same;
            for (int id:active) if (history.at(id).repeats(p)) same.push_back(id);
            if (same.size()<2) continue;
            auto now=[&](int id){const auto& h=history.at(id);return h.cells[h.size-1];};
            auto group=nearby(same,p,tasks,now,[&](int id){return history.at(id).moving(p);});
            if (!group.ids.empty()) return group;
        }
        return {};
    }
};

using Detector=PeriodDetector<maxPeriod>;

struct Plan {
    int mover=0,requester=0;
    std::map<int,int> operations;
    DropletPositions expected;
    std::vector<Point> path; // next destination at the back, as in Router::soloPath
    Point wanted{};

    void track(const Router& r,int id) {
        expected[id]=StallObserver::positions(r).at(id);
        operations[id]=StallObserver::liveTasks(r).at(id).operation;
    }

    bool apply(const Router& r,const std::vector<PibtAgent>& agents,PibtAssignment& assigned) {
        auto proposed=assigned.destinations;
        size_t found=0;
        for (size_t i=0;i<agents.size();++i) {
            const auto& a=agents[i];
            const int id=a.droplet;
            if (!operations.count(id)) continue;
            if (operations.at(id)!=StallObserver::liveTasks(r).at(id).operation ||
                !(a.current==expected.at(id))) return false;
            const auto next=id==mover?path.back():(id==requester && path.size()==1)?wanted:a.current;
            if (std::none_of(a.candidates.begin(),a.candidates.end(),
                             [&](auto c){return c.destination==next;})) return false;
            proposed[i]=next;
            ++found;
        }
        if (found!=operations.size()) return false;
        for (size_t i=0;i<agents.size();++i) {
            if (!operations.count(agents[i].droplet)) continue;
            for (size_t j=0;j<agents.size();++j)
                if (i!=j && distance(proposed[i],proposed[j])<2) return false;
        }
        expected[mover]=path.back();
        path.pop_back();
        assigned.destinations.swap(proposed);
        return true;
    }
};

inline Plan single(const Router& r,const Group& group,bool hold) {
    Plan plan;
    for (int id:group.ids) {
        auto path=StallObserver::frozenDetour(r,id);
        if (path.empty() || (plan.mover && path.size()>=plan.path.size())) continue;
        plan.mover=id;
        plan.path=std::move(path);
    }
    if (plan.mover) {
        for (int id:group.ids) if (hold || id==plan.mover) plan.track(r,id);
    }
    return plan;
}

// A bounded fallback only when every frozen route is unavailable.
// Try clearing one downhill cell; no assumption about subsequent steps.
inline Plan yield(const Router& r,const Group& group,int requester=0) {
    const auto& pos=StallObserver::positions(r);
    const auto dirs={Point{0,-1},Point{0,1},Point{-1,0},Point{1,0}};
    auto clear=[&](int id,Point p) {
        if (StallObserver::candidateCost(r,id,p)<0) return false;
        for (auto [other,q]:pos) if (other!=id && distance(p,q)<2) return false;
        return true;
    };
    for (int a:group.ids) for (auto d:dirs) {
        if (requester && a!=requester) continue;
        const auto start=pos.at(a);
        const Point wanted{start.x+d.x,start.y+d.y};
        int cost=StallObserver::candidateCost(r,a,wanted);
        if (cost<0 || cost>=StallObserver::fieldCost(r,a,start)) continue;
        std::vector<int> blockers;
        for (auto [id,p]:pos) if (id!=a && distance(wanted,p)<2) blockers.push_back(id);
        if (blockers.size()!=1 || !std::binary_search(group.ids.begin(),group.ids.end(),blockers[0])) continue;
        int b=blockers[0];
        for (auto delta:dirs) {
            Point p=pos.at(b);
            std::vector<Point> route;
            for (int k=1;k<=2;++k) {
                p={p.x+delta.x,p.y+delta.y};
                if (!clear(b,p) || p==StallObserver::liveTasks(r).at(b).target) break;
                route.push_back(p);
                if (distance(wanted,p)<2) continue;
                route.push_back(p);
                route.push_back(p);
                Plan plan;
                plan.mover=b;
                plan.requester=a;
                plan.wanted=wanted;
                plan.path.assign(route.rbegin(),route.rend());
                for (int id:group.ids) plan.track(r,id);
                return plan;
            }
        }
    }
    return {};
}

struct Event {
    int tick,period;
    std::vector<int> members;
    int mover,requester,length,end=0;
    bool complete=false;
};

struct Controller {
    char method;
    Detector detector;
    Plan plan;
    int previous=0,firstChange=0,changes=0;
    std::vector<Event> events;

    void act(int tick,const Router& r,const std::vector<PibtAgent>& agents,PibtAssignment& assigned) {
        if (previous+1!=tick) {
            detector.reset();
            plan={};
        }
        previous=tick;
        if (!plan.mover) {
            auto group=detector.detect(tick,agents,StallObserver::liveTasks(r));
            if (group.ids.empty()) return;
            plan=single(r,group,method!='S');
            if (!plan.mover && method=='Y') plan=yield(r,group);
            events.push_back({tick,group.period,group.ids,plan.mover,plan.requester,int(plan.path.size())});
            detector.reset();
            if (!plan.mover) return;
        }
        auto& event=events.back();
        event.end=tick;
        auto old=assigned.destinations;
        if (!plan.apply(r,agents,assigned)) {
            plan={};
            return;
        }
        if (old!=assigned.destinations) {
            ++changes;
            if (!firstChange) firstChange=tick;
        }
        if (plan.path.empty()) {
            event.complete=true;
            plan={};
        }
    }
};
} // namespace cycle_recovery
