#pragma once
#include "dmf/routing_task.hpp"
#include <map>
#include <set>
#include <vector>

namespace wait_probe {
struct Trace {
    int feedbackTick=0;
    struct Reset { int step,id,wait; };
    struct Attempt { int step,id,wait; bool cycle,immediate,open; };
    struct Cell { int step,x,y; };
    std::vector<Reset> saved;
    std::vector<Attempt> checks;
    std::vector<Cell> released;

    void mapChange(int tick,int width,const std::vector<unsigned char>& oldMap,
                   const std::vector<unsigned char>& newMap) {
        // An update following feedback first becomes visible to the next command.
        const int next=tick+(tick==feedbackTick);
        for (int i=0;i<int(oldMap.size());++i)
            if (oldMap[i] && !newMap.at(i)) released.push_back({next,i%width,i/width});
    }
};
inline thread_local Trace* trace=nullptr;
struct Observe {
    Trace* previous=trace;
    explicit Observe(Trace& value) { trace=&value; }
    ~Observe() { trace=previous; }
};
// Eligibility for one immediate search is independent of the accumulated wait.
struct Retention {
    struct Stamp { int operation; dmf::Point goal, position; int refreshed=0; };
    bool restore=false;
    int focusStep=0,focusId=0,feedbackTick=0,extra=0;
    int tick=0, onlyDrop=0, saves=0;
    std::set<int> onlyTicks;
    std::map<int,Stamp> lastWait;

    bool eligible(int id) const {
        if (!restore || (focusStep && (focusStep!=tick || focusId!=id))) return false;
        auto it=lastWait.find(id);
        return it!=lastWait.end() && it->second.refreshed==tick;
    }

    void feedback(const dmf::RoutingTask& task,dmf::Point p,int waiting) {
        feedbackTick=tick;
        if (trace) trace->feedbackTick=tick;
        if (waiting) lastWait[task.droplet]={task.operation,task.target,p};
        else lastWait.erase(task.droplet);
    }

    template<class States,class Tasks,class Positions>
    void update(States& states,const Tasks& tasks,const Positions& positions) {
        for (auto it=states.begin();it!=states.end();) {
            const int id=it->first;
            const auto prev=lastWait.find(id);
            const auto live=tasks.find(id);
            const int waiting=it->second.stationary;
            bool keep=waiting>0 && prev!=lastWait.end() && live!=tasks.end()
                && (!onlyDrop || (onlyDrop==id && onlyTicks.count(tick)))
                && prev->second.operation==live->second.operation
                && prev->second.goal==live->second.target
                && prev->second.position==positions.at(id);
            if (!keep) {
                it=states.erase(it);
                continue;
            }
            // Never reuse a path or a cycle history across a map change.
            it->second={};
            it->second.stationary=waiting;
            ++saves;
            const int next=tick+(feedbackTick==tick);
            prev->second.refreshed=next;
            if (trace) trace->saved.push_back({next,id,waiting});
            ++it;
        }
    }
};
inline thread_local Retention* active=nullptr;
struct Scope {
    Retention* saved=active;
    explicit Scope(Retention* value) {active=value;}
    ~Scope() {active=saved;}
};
} // namespace wait_probe
