#pragma once
#include "cycle_recovery.hpp"
#include "dmf/dynamic_dag.hpp"

namespace detour_prediction {
using namespace dmf;
using cycle_recovery::distance;

struct Features {
    int id,length,opened,remaining,exposure; // exposure in twelfths (prefix of 1..4)
    auto key(char method) const {
        return std::make_tuple(method=='J'||method=='U' ? -opened : 0,
                               method=='J'||method=='K' ? -remaining : 0,
                               method=='J'||method=='S' ? exposure : 0,
                               length,id);
    }
    bool operator==(const Features& b) const { return key('J')==b.key('J'); }
};

struct Exit {
    int blocked,owner;
    Point cell;
};

// Predict geometric clearance only. The original router still checks each action.
inline std::vector<Exit> exits(const Router& r,const cycle_recovery::Group& local) {
    const auto& pos=StallObserver::positions(r);
    std::vector<Exit> result;
    for (int id:local.ids) {
        const Point p=pos.at(id);
        const int here=StallObserver::candidateCost(r,id,p);
        if (here<0) continue;
        const auto first=result.size();
        for (Point q:std::array<Point,4>{{{p.x-1,p.y},{p.x+1,p.y},{p.x,p.y-1},{p.x,p.y+1}}}) {
            const int cost=StallObserver::candidateCost(r,id,q);
            if (cost<0 || cost>=here) continue;
            int owner=0;
            for (const auto& [other,at]:pos) {
                if (other==id || distance(at,q)>=2) continue;
                if (owner) {owner=-1; break;}
                owner=other;
            }
            if (owner==0) {
                result.resize(first); // this drop already has an open downhill neighbour
                break;
            }
            if (owner>0) result.push_back({id,owner,q});
        }
    }
    return result;
}

inline int remaining(const Router& r,const DynamicDag& dag,bool review,int id) {
    const auto& t=StallObserver::liveTasks(r).at(id);
    const Point p=StallObserver::positions(r).at(id);
    const int travel=std::abs(p.x-t.target.x)+std::abs(p.y-t.target.y);
    // Same stage times as the existing review and output/waste protocols.
    const auto op=dag.operationType(t.operation);
    if (op==OperationType::Mix) return travel+(review?29:6);
    if (op==OperationType::Detect) return travel+(review?38:2);
    if (review && op==OperationType::Waste) return travel+41;
    return travel+1;
}

inline Features evaluate(const Router& r,const DynamicDag& dag,bool review,
                         const std::vector<Exit>& exits,int id,const std::vector<Point>& path) {
    const int length=int(path.size()),h=std::min(4,length);
    const Point last=path[length-h];
    const Point before=h==1?StallObserver::positions(r).at(id):path[length-h+1];
    Features f{id,length,0,remaining(r,dag,review,id),0};
    int counted=0;
    // Exits are grouped by blocked drop. Count at most one opening per neighbour.
    for (const auto& e:exits) {
        if (e.owner!=id || e.blocked==counted ||
            distance(e.cell,last)<2 || distance(e.cell,before)<2) continue;
        counted=e.blocked;
        ++f.opened;
        f.remaining=std::max(f.remaining,remaining(r,dag,review,counted));
    }
    for (int i=1;i<=h;++i) {
        for (const auto& [other,t]:StallObserver::liveTasks(r)) {
            if (other==id || distance(path[length-i],StallObserver::positions(r).at(other))>2) continue;
            f.exposure+=12/h;
            break;
        }
    }
    return f;
}

struct Event {
    int tick;
    std::vector<Features> options;
    int choose(char method) const {
        if (options.empty()) return 0;
        auto less=[method](const auto& a,const auto& b){return a.key(method)<b.key(method);};
        return std::min_element(options.begin(),options.end(),less)->id;
    }
};

struct Selector {
    char mode;
    bool review;
    bool record=false;
    int change=-1,forced=0;
    std::vector<Event> events;

    void select(int tick,const Router& r,const DynamicDag& dag,
                const cycle_recovery::Group& local,cycle_recovery::Plan& plan) {
        const auto blocked=exits(r,local);
        Event event{tick};
        const bool overrideNow=record && change==int(events.size());
        Features best{};
        plan={};
        for (int id:local.ids) {
            auto path=StallObserver::frozenDetour(r,id);
            if (path.empty()) continue;
            const auto f=evaluate(r,dag,review,blocked,id,path);
            if (record) event.options.push_back(f);
            if (overrideNow ? id!=forced : (plan.mover && best.key(mode)<=f.key(mode))) continue;
            best=f;
            plan.mover=id;
            plan.path=std::move(path);
        }
        if (plan.mover) plan.track(r,plan.mover);
        if (overrideNow && plan.mover!=forced) throw std::logic_error("option disappeared");
        if (record) events.push_back(std::move(event));
    }
};
} // namespace detour_prediction
