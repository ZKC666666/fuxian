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

struct Missed {
    int due=0, task=0, blocker=0;
    bool valid(int now,int operation,const Wait& w) const {
        return due>0 && now>due && now<=due+3 && w.tick+1==now &&
               task==operation && w.task==operation && w.age==4+now-due &&
               blocker>0 && w.same==blocker;
    }
};

struct Rechecks {
    int failed=0, reselected=0, replaced=0;
    int queued=0, valid=0, chosen=0, started=0;
    std::array<Missed,65> pending{};
    int size=0;
    void clear() {
        if(size) pending.fill({});
        size=0;
    }
};

struct Policy {
    char arm;
    std::array<Wait,65> waits{};
    long_wait_trials::Recorder recorder;
    Requests single,pair;
    std::optional<onset_trials::Attempt> active;
    int last=0, lastRequest=0;
    // The original C/E policies leave both switches off.
    bool reselect=false, defer=false;
    Rechecks checks;

    void collect(int tick,const Router& r,const Agents& agents,const PibtAssignment& assigned) {
        for(size_t i=0;i<agents.size();++i) {
            const auto& a=agents[i];
            const auto& w=waits.at(a.droplet);
            if(w.age!=4 || !(a.current==assigned.destinations[i])) continue;
            if(active->plan.operations.count(a.droplet)) continue;
            int op=StallObserver::liveTasks(r).at(a.droplet).operation;
            if(w.action(arm,tick,op)!='J') continue;
            checks.pending.at(a.droplet)={tick,op,w.same};
            ++checks.size;
            ++checks.queued;
        }
    }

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
        bool delayed=false;
        for(size_t i=0;i<agents.size();++i) {
            const auto& a=agents[i];
            if(!(a.current==assigned.destinations[i])) continue;
            const auto& w=waits.at(a.droplet);
            const int op=StallObserver::liveTasks(r).at(a.droplet).operation;
            const bool pending=checks.size && checks.pending.at(a.droplet).valid(tick,op,w);
            if(pending) ++checks.valid;
            const char choice=pending?'J':w.action(arm,tick,op);
            if(choice && (!id || w.age>waits[id].age || (w.age==waits[id].age && a.droplet<id))) {
                id=a.droplet;
                action=choice;
                delayed=pending;
            }
        }
        checks.clear();
        if(!id) return;
        if(delayed) ++checks.chosen;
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
        if(delayed) ++checks.started;
        ++count.steps;
        count.changed+=active->change;
    }

    void act(int tick,const Router& r,const Agents& agents,PibtAssignment& assigned) {
        if(last+1!=tick) {
            active.reset();
            checks.clear();
        }
        last=tick;
        if(active) {
            auto& count=active->method=='S'?single:pair;
            int previous=active->change;
            if(active->advance(r,agents,assigned)) {
                ++count.steps;
                count.changed+=active->change-previous;
                if(defer) collect(tick,r,agents,assigned);
            } else {
                // Plan::apply commits only on success. The provisional moves
                // are intact, and wait history still ends on the previous tick.
                active.reset();
                ++checks.failed;
                if(reselect) {
                    int tried=single.tries+pair.tries;
                    start(tick,r,agents,assigned);
                    checks.reselected+=single.tries+pair.tries-tried;
                    checks.replaced+=active.has_value();
                }
            }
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
