namespace branch_trace {
using preview_audit::Case;
using preview_audit::Path;
using swap_trials::Trial;
using site_preview::series;
using cycle_recovery::distance;

// Only the current assignment is visible here. IDs in this benchmark are
// 1..2n for inputs, 2n+1..3n for detection and 3n+1..4n for terminal routes.
struct Departure {
    int tick=0, peer=0;
    bool moving=false, held=false;
};

struct Watch {
    int n;
    char policy;
    std::vector<Departure> events;
    std::vector<Point> before;
    std::ostringstream overrides, searches;
    swap_trials::Recovery::Choice onPlan=[this](int t,const Router&,const auto& group,
                                               const auto&,const auto& plan) {
        searches << t << '/' << plan.mover;
        for (int id:group.ids) searches << '/' << id;
        searches << ' ';
    };

    Watch(int size,char mode):n(size),policy(mode),events(n) {}

    void inspect(int tick,const std::vector<PibtAgent>& agents,PibtAssignment& assigned) {
        require(assigned.complete && agents.size()==assigned.destinations.size(),"invalid PIBT assignment");
        for (size_t i=0;i<agents.size();++i) {
            const auto& a=agents[i];
            if (policy=='O' && !(before.at(i)==assigned.destinations[i])) {
                const auto p=before[i], q=assigned.destinations[i];
                overrides << tick << '/' << a.droplet << '/' << p.x << '/' << p.y
                          << '/' << q.x << '/' << q.y << ' ';
            }
            if (a.droplet<=3*n) continue;
            auto& event=events.at(a.droplet-3*n-1);
            if (event.tick) continue;
            event.tick=tick;
            auto& next=assigned.destinations[i];
            if (a.current==next) continue;
            event.moving=true;
            for (const auto& b:agents) {
                if (b.droplet<=2*n && distance(a.current,b.current)>2 && distance(next,b.current)==2) {
                    event.peer=b.droplet;
                    break;
                }
            }
            if (policy!='D' && !(policy=='C' && event.peer)) continue;
            if (std::none_of(a.candidates.begin(),a.candidates.end(),
                    [&](const auto& slot){return slot.destination==a.current;})) continue;
            for (size_t j=0;j<agents.size();++j) {
                if (i!=j) require(distance(a.current,assigned.destinations[j])>=2,"unsafe hold");
            }
            next=a.current;
            event.held=true;
        }
    }

    swap_trials::StepObserver hook() {
        return [this](int tick,const auto& agents,auto& assignment){inspect(tick,agents,assignment);};
    }

    swap_trials::StepObserver initial() {
        if (policy!='O') return {};
        return [this](int,const auto&,const auto& result){before=result.destinations;};
    }
};

struct Sample {
    Watch watch;
    std::vector<decision_probe::Search> searches;
    std::vector<std::array<int,3>> cleared;
    Trial trial;

    Trial simulate(const Case& c,char method,char policy) {
        if (policy=='B') return Trial(c,method);
        if (policy!='O') return Trial(c,method,watch.hook());
        decision_probe::Replay log;
        log.searches=&searches;
        log.cleared=&cleared;
        decision_probe::Scope scope(log);
        return Trial(c,method,watch.hook(),watch.initial(),&watch.onPlan);
    }

    Sample(const Case& c,char method,char policy)
        :watch(c.input.count,policy),trial(simulate(c,method,policy)) {}
};

char symbol(const MoveCommand& move) {
    if (move.from==move.to) return '.';
    if (move.from.x!=move.to.x) return move.to.x>move.from.x?'R':'L';
    return move.to.y>move.from.y?'D':'U';
}

// Encode a complete route by departure step, first position, arrival, target
// and unit actions. A zero-length route arrives immediately upon assignment.
void saveHistory(std::ostream& out,std::ostream& audit,const Case& c,int flip,char m,const Sample& s) {
    auto compact=[](std::string log) {
        if (!log.empty()) log.pop_back();
        return log;
    };
    std::ostringstream searches,cleared;
    for (const auto& e:s.searches)
        searches << e.step << '/' << e.id << '/' << e.length << '/' << e.first.x
                 << '/' << e.first.y << ' ';
    for (const auto& [tick,id,wait]:s.cleared) cleared << tick << '/' << id << '/' << wait << ' ';
    audit << c.prefix(m) << flip << ',' << compact(s.watch.searches.str()) << ','
          << compact(s.watch.overrides.str()) << ',' << compact(searches.str()) << ','
          << compact(cleared.str()) << '\n';
    const auto& result=s.trial.result;
    const auto& log=result.log;
    const int n=c.input.count;
    require(log.finish>0 && int(log.routes.size())==4*n,"historical replay did not finish");
    std::vector<Point> start(4*n+1);
    std::vector<std::string> paths(4*n+1);
    for (const auto& pulse:result.history.pulses) {
        for (const auto& move:pulse.moves) {
            auto& path=paths.at(move.droplet);
            if (path.empty()) start[move.droplet]=move.from;
            path+=symbol(move);
        }
    }
    out << c.prefix(m) << flip << ',' << log.finish << ',' << c.input.outcomes << ',';
    series(out,s.trial.modules);
    out << ',';
    for (int k=0;k<n;++k) {
        const auto& e=s.watch.events[k];
        const int detect=wave_trials::revealed(s.trial,n,k);
        require(e.tick==detect+1,"unexpected terminal dispatch");
        if (k) out << ' ';
        out << e.tick << '/' << e.peer;
    }
    out << ',';
    for (int id=1;id<=4*n;++id) {
        const auto& r=log.routes.at(id);
        const auto& path=paths[id];
        const Point p=path.empty()?r.target:start[id];
        require(int(path.size())==r.moved+r.idle,"incomplete movement history");
        if (id>1) out << ' ';
        out << r.issued << '/' << p.x << '/' << p.y << '/' << r.arrival << '/'
            << r.target.x << '/' << r.target.y << '/' << path;
    }
    out << '\n';
}

void histories(const Path& root,const Path& previous) {
    const auto batch=swap_inputs::batch("replica");
    wave_trials::checkInputs(previous/"replica",batch);
    std::ofstream out(root/"history.csv");
    std::ofstream audit(root/"recovery.csv");
    audit << "layout,variant,level,method,flip,searches,overrides,bfs,cleared\n";
    out << "layout,variant,level,method,flip,finish,outcomes,modules,alerts,routes\n";
    int cases=0;
    for (const auto& c:batch) {
        if (c.input.variant!="draw0") continue;
        const Sample b(c,'B','O');
        if (!b.trial.decision.accept) continue;
        const Sample a(c,'A','O');
        saveHistory(out,audit,c,-1,'A',a);
        saveHistory(out,audit,c,-1,'B',b);
        for (int k=0;k<c.input.count;++k) {
            auto changed=c;
            auto& outcome=changed.input.outcomes[k];
            outcome=outcome=='O'?'W':'O';
            for (char m:std::string("AB")) {
                const auto& before=(m=='A'?a:b).trial;
                const Sample after(changed,m,'O');
                const int reveal=wave_trials::revealed(before,c.input.count,k);
                require(before.modules==after.trial.modules && reveal>0 &&
                    reveal==wave_trials::revealed(after.trial,c.input.count,k),"branch leak");
                checkPrefix(before.result.history,after.trial.result.history,reveal);
                saveHistory(out,audit,changed,k,m,after);
            }
            ++cases;
        }
    }
    out.flush();
    audit.flush();
    require(out.good() && audit.good() && cases==1387,"historical trace incomplete");
}

void evaluate(const Path& root) {
    const auto batch=swap_inputs::batch("trace");
    wave_trials::checkInputs(root/"trace",batch);
    std::ofstream out(root/"runs.csv");
    out << "layout,variant,level,method,n,finish,eligible,modules,seen,moving,alarms,holds,first,cycles_ns\n";
    int previous=0,order=0;
    for (const auto& c:batch) {
        if (previous!=c.input.count) {
            previous=c.input.count;
            for (char p:std::string("BCD")) Sample(c,'B',p);
        }
        std::map<char,Sample> runs;
        for (int j=0;j<3;++j) {
            char p="BCD"[(order+j)%3];
            runs.try_emplace(p,c,'B',p);
        }
        ++order;
        const auto& base=runs.at('B').trial;
        for (const auto& [p,s]:runs) {
            const auto& t=s.trial;
            require(t.modules==base.modules,"placement changed");
            int held=0,seen=0,moving=0,alarms=0,first=0;
            for (const auto& e:s.watch.events) {
                seen+=e.tick>0;
                moving+=e.moving;
                alarms+=e.peer>0;
                if (!e.held) continue;
                ++held;
                if (!first || e.tick<first) first=e.tick;
            }
            if (first) checkPrefix(base.result.history,t.result.history,first-1);
            else if (p!='B') dependency_trials::match(base.result.history,t.result.history);
            out << c.prefix(p) << c.input.count << ',' << t.result.log.finish << ',' << t.decision.accept << ',';
            series(out,t.modules);
            out << ',' << seen << ',' << moving << ',' << alarms << ',' << held << ',' << first << ',';
            series(out,t.clock.cycles);
            out << '\n';
        }
    }
    out.flush();
    require(out.good(),"cannot write intervention results");
}

void run(const Path& root,const Path& previous,const std::string& mode) {
    delay_pilot::timelineEnabled=true;
    if (mode=="history") histories(root,previous);
    else if (mode=="test") evaluate(root);
    else throw std::invalid_argument("unknown trace study");
    delay_pilot::timelineEnabled=false;
}
} // namespace branch_trace
