#pragma once
#include "dmf/routing_task.hpp"
#include <map>
#include <set>

namespace wait_probe {
// Only enabled for the single-event replay or the explicit K arm.
struct Retention {
    struct Stamp { int operation; dmf::Point goal, position; };
    int tick=0, onlyDrop=0, saves=0;
    std::set<int> onlyTicks;
    std::map<int,Stamp> lastWait;

    void feedback(const dmf::RoutingTask& task,dmf::Point p,int waiting) {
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
