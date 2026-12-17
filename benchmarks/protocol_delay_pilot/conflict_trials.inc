namespace conflict_trials {
using namespace impact_trials;
using conflict::Mode;
using conflict::Event;
using conflict::Trial;

void verifySwap() {
    const DropletGeometry geometry(1,2);
    std::vector<PibtAgent> agents{
        {1,{0,0},{{{1,0},0},{{0,0},0}}},
        {2,{2,2},{{{2,1},0},{{2,2},0}}}};
    auto test=[&] {
        auto plan=assignPibtStep(agents,geometry);
        require(plan.complete,"test assignment incomplete");
        return conflict::alternate(3,agents,geometry,plan.destinations,0,1);
    };
    auto e=test();
    require(e && e->fallback1==Point{0,0} && e->fallback2==Point{2,2},"wrong pair fallback");
    agents.push_back({3,{3,0},{{{3,0},0}}});
    require(!test(),"third-party conflict ignored");
    agents.pop_back();
    agents[1].candidates.erase(agents[1].candidates.begin());
    require(!test(),"forced wait changed");
}

void checkChange(const Run& base,const Run& alt,const Event& e) {
    checkPrefix(base,alt,e.step-1);
    const auto& a=base.pulses.at(e.step-1).moves;
    const auto& b=alt.pulses.at(e.step-1).moves;
    require(a.size()==b.size(),"replay changed task count");
    int changed=0;
    for (size_t i=0;i<a.size();++i) {
        const auto id=a[i].droplet;
        require(id==b[i].droplet && a[i].from==b[i].from,"wrong conflict state");
        if (id==e.first || id==e.second) {
            const bool first=id==e.first;
            require(a[i].to==(first?e.preferred1:e.fallback2) &&
                    b[i].to==(first?e.fallback1:e.preferred2) && !(a[i].to==b[i].to),
                    "unexpected local decision");
            ++changed;
        } else require(sameMove(a[i],b[i]),"third-party change");
    }
    require(changed==2,"pair missing");
}

Measurement simulateOrder(const Input& in, Trial& trial) {
    Files noTrace;
    return measure(in,ordered,{},noTrace,nullptr,nullptr,&trial);
}

enum class Study { Main, Audit };

int census(const Input& in,const std::string& prefix,std::ostream& events,Study study) {
    Trial scan{Mode::Census};
    const auto base=simulateOrder(in,scan);
    std::set<std::pair<int,int>> seen;
    for (const auto& e:scan.events) {
        const bool different=e.byDistance()*e.byRisk()==-1;
        const bool replay=different && seen.insert(std::minmax(e.first,e.second)).second;
        int reverse=0;
        if (replay || study==Study::Audit) {
            Trial other{Mode::Replay};
            other.target=e;
            const auto alt=simulateOrder(in,other);
            require(other.swaps==1,"missed intervention");
            checkChange(base.history,alt.history,e);
            reverse=alt.log.finish;
        }
        events << prefix << e.step << ',' << e.first << ',' << e.second << ','
               << e.a.distance << ',' << e.b.distance << ',' << e.a.risk << ',' << e.b.risk << ','
               << e.a.fixed << ',' << e.b.fixed << ',' << e.byDistance() << ',' << e.byRisk()
               << ',' << base.log.finish << ',' << reverse;
        for (auto p:{e.from1,e.from2,e.preferred1,e.preferred2,e.fallback1,e.fallback2})
            events << ',' << p.x << '/' << p.y;
        events << '\n';
    }
    std::cout << prefix << scan.events.size() << " conflicts, " << seen.size() << " first disagreements\n";
    return base.log.finish;
}

void online(const Input& in,const std::string& prefix,std::ostream& runs) {
    constexpr Mode modes[]={Mode::Baseline,Mode::Distance,Mode::Risk,Mode::Fixed};
    const char* names[]={"original","A","D","fixed"};
    for (int round=0;round<=4;++round) {
        for (int offset=0;offset<4;++offset) {
            const int index=(round+offset)%4;
            Trial trial{modes[index]};
            const auto result=simulateOrder(in,trial);
            runs << prefix << round << ',' << names[index] << ',' << result.log.finish
                 << ',' << trial.choices << ',' << trial.swaps << ',' << trial.times.size() << ',';
            for (size_t i=0;i<trial.times.size();++i)
                runs << (i?" ":"") << trial.times[i];
            runs << '\n';
        }
    }
}

// Post-hoc diagnosis: restore the unmodified policy after k actual swaps.
void tracePrefix(const Input& in,std::ostream& out,std::ostream& movements) {
    for (int limit=0;limit<=3;++limit) {
        Trial trial{Mode::RiskPrefix};
        trial.swapLimit=limit;
        const auto result=simulateOrder(in,trial);
        out << in.name << ',' << in.variant << ',' << limit << ',' << result.log.finish;
        if (limit>=2) {
            int step=0;
            for (const auto& pulse:result.history.pulses) {
                ++step;
                if (step<9 || (step>15 && step<496)) continue;
                for (const auto& move:pulse.moves) {
                    if (step<496 && move.droplet!=22 && move.droplet!=27) continue;
                    auto goal=result.log.routes.at(move.droplet).target;
                    movements << in.name << ',' << in.variant << ',' << limit << ',' << step
                              << ',' << move.droplet << ',' << move.from.x << '/' << move.from.y
                              << ',' << move.to.x << '/' << move.to.y << ',' << goal.x << '/' << goal.y << '\n';
                }
            }
        }
        for (const auto& e:trial.events)
            out << ',' << e.step << '/' << e.first << '/' << e.second;
        for (int k=trial.swaps;k<3;++k) out << ',';
        out << '\n';
    }
}

void run(const std::filesystem::path& dir,Study study) {
    priority_trials::verifyEstimator();
    verifySwap();
    std::filesystem::create_directories(dir);
    std::ofstream events(dir/(study==Study::Main?"events.csv":"audit_all.csv")),runs;
    if (study==Study::Main) runs.open(dir/"runs.csv");
    else runs.open(dir/"inputs.csv");
    std::ofstream trace,movements;
    if (study==Study::Audit) {
        trace.open(dir/"prefix.csv");
        movements.open(dir/"prefix_moves.csv");
        movements << "layout,variant,limit,step,drop,from,to,goal\n";
        trace << "layout,variant,limit,finish,swap1,swap2,swap3\n";
    }
    events << "layout,variant,n,step,first,second,A1,A2,D1,D2,F1,F2,A,D,base,reverse,"
              "from1,from2,preferred1,preferred2,fallback1,fallback2\n" << std::setprecision(17);
    if (study==Study::Main)
        runs << "layout,variant,n,round,method,finish,choices,swaps,decisions,times_ns\n";
    else runs << "layout,variant,n,outcomes,finish,ports\n";
    delay_pilot::timelineEnabled=true;
    for (int n:{9,12,15,25}) {
        for (const auto& in:priority_trials::unseen(n)) {
            const auto prefix=in.name+","+in.variant+","+std::to_string(n)+",";
            const int finish=census(in,prefix,events,study);
            if (study==Study::Main) online(in,prefix,runs);
            else {
                if (in.name=="new15_2") tracePrefix(in,trace,movements);
                runs << prefix << in.outcomes << ',' << finish << ',';
                for (const auto& [name,p]:in.ports)
                    runs << (name==in.ports.begin()->first?"":" ") << name << '=' << p.x << '/' << p.y;
                runs << '\n';
            }
            events.flush();
            runs.flush();
            require(events.good() && runs.good(),"conflict output failed");
        }
    }
    if (study==Study::Audit) {
        trace.flush();
        movements.flush();
        require(trace.good() && movements.good(),"diagnostic output failed");
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace conflict_trials
