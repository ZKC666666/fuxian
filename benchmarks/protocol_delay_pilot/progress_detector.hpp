#pragma once
#include "cycle_recovery.hpp"
#include <cstdlib>

namespace cycle_recovery {

class ProgressDetector {
    static constexpr int patience=12;
    struct State {
        int tick=0,operation=0,best=0,improved=0,moved=0;
        Point position{},target{};

        bool record(int t,const RoutingTask& task,Point p) {
            const int gap=std::abs(p.x-task.target.x)+std::abs(p.y-task.target.y);
            if (tick==0 || tick+1!=t || operation!=task.operation || !(target==task.target)) {
                *this={t,task.operation,gap,t,0,p,task.target};
                return false;
            }
            if (!(position==p)) moved=t;
            if (gap<best) {
                best=gap;
                improved=t;
            }
            position=p;
            tick=t;
            return t-improved>=patience;
        }
    };
    std::map<int,State> states;
public:
    void reset() {states.clear();}

    Group detect(int tick,const std::vector<PibtAgent>& agents,const std::map<int,RoutingTask>& tasks) {
        std::vector<int> stalled;
        for (const auto& a:agents)
            if (states[a.droplet].record(tick,tasks.at(a.droplet),a.current))
                stalled.push_back(a.droplet);
        return nearby(stalled,0,tasks,
            [&](int id){return states.at(id).position;},
            [&](int id){return states.at(id).moved>tick-patience;});
    }
};

} // namespace cycle_recovery
