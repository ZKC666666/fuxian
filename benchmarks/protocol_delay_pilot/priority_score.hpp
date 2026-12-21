#pragma once
#include "impact_trace.hpp"

#include <cmath>
#include <vector>

namespace priority_check {
using namespace dmf;

struct Forecast {
    int normal, alternative;
    double probability; // probability of the alternative branch
    double cdf(int limit) const {
        return (normal<=limit ? 1-probability : 0) + (alternative<=limit ? probability : 0);
    }
};

struct Group {
    std::map<int,int> remaining;
    Forecast tail{};
    int longest(int delayed=0) const {
        int longest=0;
        for (auto [id,distance] : remaining)
            longest=std::max(longest,distance+(id==delayed?5:0));
        return longest;
    }
};

inline int distance(Point p, Point q) {
    return std::abs(p.x-q.x)+std::abs(p.y-q.y);
}

struct Score {
    int step, distance, waited, dag, group;
    double risk=0, fixed=0;
};

// Distribution of completion times relative to the last input's arrival.
// Unrevealed branches use constant priors and nominal, obstacle-free transport.
inline Forecast tail(bool review, bool retry, OperationType type, Point center, int edge, int dagTail) {
    if (!review && (type==OperationType::Mix || type==OperationType::Detect)) {
        return {dagTail+distance(center,{edge,0})+1,dagTail+distance(center,{0,edge})+1,0.30};
    }
    if (review && type==OperationType::Detect && !retry) {
        // Extra waste route, waste completion, two ticks for dispensing, a
        // nominal six-step trip back to a module, then the eight-step recheck.
        return {dagTail,dagTail+distance(center,{0,edge})+1+2+6+8,0.10};
    }
    return {dagTail,dagTail,0};
}

// Ordered group-relative estimate of the extra time required for all
// currently moving groups to finish if one candidate loses five steps.
inline double marginal(const std::map<int,Group>& groups, int groupId, int drop, bool fixed) {
    const auto& group=groups.at(groupId);
    const int original=group.longest(), paused=group.longest(drop);
    const auto contribution=[&](int extra) {
        double increase=0;
        for (int time=original+extra; time<paused+extra; ++time) {
            double probability=1;
            for (const auto& [id,other] : groups) {
                if (id==groupId) continue;
                const int left=time-other.longest();
                probability *= fixed ? double(other.tail.normal<=left) : other.tail.cdf(left);
                if (!probability) break;
            }
            increase+=probability;
        }
        return increase;
    };
    const auto& t=group.tail;
    const auto p=fixed ? 0.0 : t.probability;
    return (1-p)*contribution(t.normal)+(p ? p*contribution(t.alternative) : 0.0);
}

// Online callers use the fixed priors. Only the explicit offline diagnostic
// supplies outcomes, indexed by the site named in the operation specification.
inline std::map<int,Score> estimate(int step, bool review, int edge,
        const std::map<int,RoutingTask>& tasks, const DropletPositions& positions,
        const DynamicDag& dag, const UpperLayer& upper, const impact::Timeline& history,
        const std::string* offlineOutcomes=nullptr) {
    std::map<int,Group> groups;
    std::map<int,Score> scores;
    for (const auto& [drop,task] : tasks) {
        const auto op=task.operation;
        const auto type=dag.operationType(op);
        const auto block=dag.operation(op).block_instance;
        const bool discard=review && type==OperationType::Waste;
        const int id=discard ? -block : op;
        const auto current=positions.at(drop);
        const int d=distance(current,task.target);
        const auto it=history.routes.find(drop);
        const int wait=it==history.routes.end()?0:it->second.idle;
        int remaining=upper.durationFor(op);
        if (!review && type==OperationType::Mix) remaining+=1+2;
        if (review && type==OperationType::Detect) remaining+=1+29;
        if (discard) remaining+=2+8+1+29;
        auto& group=groups[id];
        const auto center=task.module_id ? upper.moduleFor(op).center() : task.target;
        const bool retry=dag.blockName(block).find("retry_")==0;
        group.tail=tail(review,retry,type,center,edge,remaining);
        if (offlineOutcomes && group.tail.probability>0) {
            const auto& name=dag.operation(op).spec_id;
            const auto site=std::stoul(name.substr(name.rfind('_')+1));
            const char branch=offlineOutcomes->at(site);
            group.tail.probability=(branch==(review?'F':'W')) ? 1.0 : 0.0;
        }
        if (discard) group.tail={remaining+6,remaining+6,0};
        group.remaining[drop]=d;
        scores[drop]={step,d,wait,d+remaining,id};
    }
    for (auto& [drop,s] : scores) {
        s.risk=marginal(groups,s.group,drop,false);
        s.fixed=marginal(groups,s.group,drop,true);
    }
    return scores;
}

struct Recorder {
    std::map<int,Score> initial;
    int sampled=0;
    void snapshot(int step, bool review, int edge, const Router& router, const DropletPositions& pos,
                  const DynamicDag& dag, const UpperLayer& upper, const impact::Timeline& history) {
        if (sampled==step) return;
        sampled=step;
        const auto& tasks=StallObserver::liveTasks(router);
        auto eligible=[&](int d) {
            auto it=history.routes.find(d);
            return it==history.routes.end() || !it->second.firstMove;
        };
        if (std::none_of(tasks.begin(),tasks.end(),[&](const auto& task){return eligible(task.first);})) return;
        for (const auto& [id,s] : estimate(step,review,edge,tasks,pos,dag,upper,history))
            if (eligible(id)) initial[id]=s;
    }
};
} // namespace priority_check
