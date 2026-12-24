namespace adaptive_trials {
using Agents = std::vector<PibtAgent>;

struct Wait {
    int tick=0, task=0, age=0, same=0;
    bool opposed=false;

    void record(int now,int operation,int stationaryPeer,bool facing) {
        if (now!=tick+1 || task!=operation) *this={};
        same=(!age || stationaryPeer==same)?stationaryPeer:0;
        opposed=stationaryPeer && facing;
        tick=now;
        task=operation;
        ++age;
    }

    char action(char arm,int now,int operation) const {
        if (now!=tick+1 || task!=operation) return 0;
        if (age==2 && (arm=='B' || arm=='D' || (arm=='E' && opposed))) return 'S';
        if (age==4 && (arm=='C' || arm=='D' || (arm=='E' && same))) return 'J';
        return 0;
    }
};

struct Requests {
    int tries=0, started=0, steps=0, changed=0;
};

struct Policy {
    char arm;
    std::array<Wait,65> waits{};
    long_wait_trials::Recorder recorder;
    Requests single,pair;
    std::optional<onset_trials::Attempt> active;
    int last=0, lastRequest=0;

    // Use the final assignment of this tick only when updating history for the next tick.
    void remember(int tick,const Router& r,const Agents& agents,const PibtAssignment& assigned) {
        std::array<bool,65> stopped{};
        bool any=false;
        for(size_t i=0;i<agents.size();++i) {
            int id=agents[i].droplet;
            stopped.at(id)=agents[i].current==assigned.destinations[i];
            any|=stopped[id];
        }
        if(!any) return;
        const auto& tasks=StallObserver::liveTasks(r);
        if(arm!='E') {
            for(const auto& a:agents) if(stopped[a.droplet])
                waits[a.droplet].record(tick,tasks.at(a.droplet).operation,0,false);
            return;
        }
        recorder.snapshot(r,agents,assigned);
        for(const auto& b:recorder.frame) if(b.cost && stopped[b.id]) {
            const auto c=recorder.examine(r,b,false);
            const bool stationary=c.downhill && !c.free && !c.fixed && !c.queue &&
                                  c.blocker>0 && stopped.at(c.blocker);
            waits[b.id].record(tick,tasks.at(b.id).operation,stationary?c.blocker:0,c.mutual);
        }
    }

    void start(int tick,const Router& r,const Agents& agents,PibtAssignment& assigned) {
        int id=0;
        char action=0;
        for(size_t i=0;i<agents.size();++i) {
            const auto& a=agents[i];
            if(!(a.current==assigned.destinations[i])) continue;
            const auto& w=waits.at(a.droplet);
            const char choice=w.action(arm,tick,StallObserver::liveTasks(r).at(a.droplet).operation);
            if(choice && (!id || w.age>waits[id].age || (w.age==waits[id].age && a.droplet<id))) {
                id=a.droplet;
                action=choice;
            }
        }
        if(!id) return;
        lastRequest=id;
        auto& count=action=='S'?single:pair;
        ++count.tries;
        onset_trials::Site site{};
        site.id=id;
        active.emplace(onset_trials::Attempt{site,action});
        active->begin(r,agents,assigned);
        if(!active->applied) {
            active.reset();
            return;
        }
        ++count.started;
        ++count.steps;
        count.changed+=active->change;
    }

    void act(int tick,const Router& r,const Agents& agents,PibtAssignment& assigned) {
        if(last+1!=tick) active.reset();
        last=tick;
        if(active) {
            auto& count=active->method=='S'?single:pair;
            int previous=active->change;
            if(active->advance(r,agents,assigned)) {
                ++count.steps;
                count.changed+=active->change-previous;
            } else active.reset();
        } else start(tick,r,agents,assigned);
        if(active && (active->applied==4 || active->plan.path.empty())) active.reset();
        remember(tick,r,agents,assigned);
    }

    cycle_probe::Hook hook() {
        if(arm=='A') return {};
        return [this](const Router& r,const Agents& agents,PibtAssignment& assigned) {
            act(site_probe::timer->tick,r,agents,assigned);
        };
    }
};
}
