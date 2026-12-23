#pragma once
#include "cycle_recovery.hpp"

namespace detour_choices {
using namespace dmf;
using cycle_recovery::Group;
using cycle_recovery::Plan;
struct Option {
    int id,length,extra,radius;
    auto key(char method) const {
        int primary=method=='M'?radius:method=='E'?extra:length;
        return std::make_tuple(primary,length,id);
    }
    bool operator==(const Option& b) const {
        return id==b.id && length==b.length && extra==b.extra && radius==b.radius;
    }
};

struct Event {
    int tick,period,original,selected,stop=0;
    bool completed=false;
    std::vector<int> members,local;
    std::vector<Option> options;
    int choose(char method) const {
        if (options.empty()) return 0;
        return std::min_element(options.begin(),options.end(),[&](auto a,auto b){
            return a.key(method)<b.key(method);
        })->id;
    }
    bool same(const Event& b) const {
        return tick==b.tick && period==b.period && original==b.original &&
               members==b.members && local==b.local && options==b.options;
    }
};

struct Log {
    char method='N';
    int replace=-1,forced=0;
    std::vector<Event> events;

    void inspect(int tick,const Router& r,const Group& core,const Group& local,Plan& plan) {
        const auto& pos=StallObserver::positions(r);
        Event e{tick,core.period,plan.mover,plan.mover,0,false,core.ids,local.ids};
        int x=0,y=0;
        for (int id:core.ids) {x+=pos.at(id).x; y+=pos.at(id).y;}
        const int count=int(core.ids.size());
        for (int id:local.ids) {
            auto path=StallObserver::frozenDetour(r,id);
            if (path.empty()) continue;
            const Point p=pos.at(id),q=StallObserver::liveTasks(r).at(id).target;
            const int length=int(path.size());
            const int extra=length-std::abs(p.x-q.x)-std::abs(p.y-q.y);
            const int radius=std::abs(count*p.x-x)+std::abs(count*p.y-y);
            e.options.push_back({id,length,extra,radius});
        }
        if (e.choose('N')!=plan.mover) throw std::logic_error("N selection drift");
        e.selected=int(events.size())==replace?forced:e.choose(method);
        if (e.selected!=plan.mover) {
            plan={};
            if (e.selected) {
                if (std::none_of(e.options.begin(),e.options.end(),[&](auto o){return o.id==e.selected;}))
                    throw std::logic_error("missing alternate");
                plan=cycle_recovery::single(r,Group{core.period,{e.selected}},false);
                if (plan.mover!=e.selected) throw std::logic_error("infeasible alternate");
            }
        }
        events.push_back(std::move(e));
    }
};
} // namespace detour_choices
