namespace cycle_trials {
using cycle_recovery::Group;

// Secondary stress test: look for a missed solo route without changing
// the original detector. Stop retrying as soon as a path is found.
template<class Detection>
struct SoloRecovery {
    bool expand;
    int window=12;
    Detection detector;
    cycle_recovery::Plan plan;
    Group group;
    int deadline=0,last=0,tries=0,first=0,who=0,changed=0;
    std::map<int,int> operations;
    using Choice = std::function<void(int,const Router&,const Group&,const Group&,cycle_recovery::Plan&)>;
    Choice* inspect=nullptr;
    Choice* selectPlan=nullptr;

    void act(int tick,const Router& r,const std::vector<PibtAgent>& agents,PibtAssignment& assigned) {
        const auto& live=StallObserver::liveTasks(r);
        if (last+1!=tick) {
            plan={};
            deadline=0;
            detector.reset();
        }
        last=tick;
        if (!plan.mover) {
            if (tick>deadline) {
                group=detector.detect(tick,agents,live);
                if (group.ids.empty()) return;
                operations.clear();
                for (int id:group.ids) operations[id]=live.at(id).operation;
                detector.reset();
                deadline=tick+window-1;
            }
            auto local=group;
            for (auto [id,op]:operations) {
                if (!live.count(id) || live.at(id).operation!=op) {
                    deadline=0;
                    return;
                }
            }
            const auto& pos=StallObserver::positions(r);
            if (expand) {
                for (const auto& a:agents) {
                    if (operations.count(a.droplet)) continue;
                    for (int id:group.ids) if (cycle_recovery::distance(pos.at(id),a.current)<=3) {
                        local.ids.push_back(a.droplet);
                        break;
                    }
                }
                std::sort(local.ids.begin(),local.ids.end());
            }
            ++tries;
            if (selectPlan) (*selectPlan)(tick,r,group,local,plan);
            else plan=cycle_recovery::single(r,local,false);
            if (inspect) (*inspect)(tick,r,group,local,plan);
            if (!plan.mover) return;
            deadline=0;
            if (!first) {
                first=tick;
                who=plan.mover;
            }
        }
        const auto before=assigned.destinations;
        if (!plan.apply(r,agents,assigned) || plan.path.empty()) plan={};
        changed+=before!=assigned.destinations;
    }
};

using RetrySolo=SoloRecovery<cycle_recovery::Detector>;

// Exploratory only. N and W differ solely in repeated tries after a miss.
void expanded(const Path& root,const std::string& name) {
    std::filesystem::create_directories(root/name);
    std::ofstream out(root/name/"expanded.csv");
    out<<"layout,variant,level,site,method,round,finish,changed,first_route,mover,tries,cycles_ns\n";
    const bool timed=name!="old";
    const std::string methods=timed?"RNYW":"NW";
    int index=0,lastSize=0;
    for (const auto& c:inputs(name)) {
        const bool warm=timed && lastSize!=c.input.count;
        if (lastSize!=c.input.count) std::cout<<name<<" "<<c.input.count<<std::endl;
        lastSize=c.input.count;
        for (char site:std::string("BC")) {
            std::map<char,Run> seen;
            for (int round=warm && site=='B'?-1:0;round<(timed?2:1);++round) {
                for (size_t j=0;j<methods.size();++j) {
                    char m=methods[(index+(round==1?methods.size()-1-j:j))%methods.size()];
                    preview_score::Selector choice{site,c.input.side,c.input.review};
                    site_probe::Timing clock;
                    RetrySolo retry{true,m=='N'?1:12};
                    Controller controller{'Y'};
                    cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assigned){
                        if (m=='Y') controller.act(clock.tick,r,agents,assigned);
                        else retry.act(clock.tick,r,agents,assigned);
                    };
                    cycle_probe::Scope scope(m=='R'?nullptr:&hook,nullptr);
                    auto result=preview_audit::simulate(c.input,choice,clock);
                    if (round<0) continue;
                    if (round) dependency_trials::match(seen.at(m),result.history);
                    else if (timed) seen.emplace(m,std::move(result.history));
                    out<<c.prefix(site)<<m<<','<<round<<','<<result.log.finish<<','
                       <<retry.changed+controller.changes<<','<<retry.first<<','<<retry.who<<','<<retry.tries<<',';
                    if (timed) series(out,clock.cycles);
                    out<<'\n';
                }
            }
        }
        ++index;
    }
    require(out.good(),"expanded write failed");
}

void sensitivity(const Path& root) {
    const auto dir=root/"focus";
    std::filesystem::create_directories(dir);
    std::ofstream out(dir/"sensitivity.csv"),actions(dir/"actions.csv");
    out<<"layout,variant,level,site,method,finish,attempts,first_route,mover,changed\n";
    actions<<"layout,variant,level,site,method,tick,id,x,y,nx,ny\n";
    for (const auto& c:inputs("focus")) for (char site:std::string("BC")) {
        for (auto m:std::string("TWKY")) {
            preview_score::Selector choice{site,c.input.side,c.input.review};
            site_probe::Timing clock;
            RetrySolo retry{m=='W'};
            Controller controller{'Y'};
            cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assigned){
                if (m=='T' || m=='W') {
                    retry.act(clock.tick,r,agents,assigned);
                    return;
                }
                controller.act(clock.tick,r,agents,assigned);
                // K keeps the same first action but drops the commitment immediately.
                if (m=='K' && controller.plan.requester) controller.plan={};
            };
            cycle_probe::Scope scope(&hook,nullptr);
            auto result=preview_audit::simulate(c.input,choice,clock);
            const auto prefix=c.prefix(site)+m+",";
            out<<prefix<<result.log.finish<<','<<retry.tries<<','<<retry.first<<','<<retry.who<<','
               <<retry.changed+controller.changes<<'\n';
            for (const auto& e:controller.events) if (e.requester) {
                for (int step=e.tick;step<=std::min(e.tick+3,int(result.history.pulses.size()));++step) {
                    for (auto cmd:result.history.pulses.at(step-1).moves)
                        if (cmd.droplet==e.mover || cmd.droplet==e.requester)
                            actions<<prefix<<step<<','<<cmd.droplet<<','<<cmd.from.x<<','<<cmd.from.y
                                   <<','<<cmd.to.x<<','<<cmd.to.y<<'\n';
                }
            }
        }
    }
    require(out.good() && actions.good(),"sensitivity output failed");
}
} // namespace cycle_trials
