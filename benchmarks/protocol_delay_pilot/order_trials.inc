namespace order_trials {
using conflict::Event;
using preview_audit::Case;
using preview_audit::Path;
using swap_trials::Trial;

// Run after cycle recovery, but never overwrite either of its amended commands.
struct Probe {
    const Event* target=nullptr;
    std::vector<Event> choices;
    std::vector<Point> before;
    int competing=0, protectedPairs=0, swaps=0;

    swap_trials::StepObserver original() {
        return [this](int tick,const auto&,const auto& result) {
            if (!target || tick==target->step) before=result.destinations;
        };
    }

    swap_trials::StepObserver hook() {
        return [this](int tick,const auto& agents,auto& assignment) {
            if (target && tick!=target->step) return;
            const DropletGeometry geometry(1,2);
            auto& dest=assignment.destinations;
            require(assignment.complete && agents.size()==dest.size() && before.size()==dest.size(),
                    "incomplete order observation");
            for (size_t i=0;i<agents.size();++i) {
                const auto& a=agents[i];
                if (target && target->first!=a.droplet) continue;
                const auto x=a.candidates.at(0).destination;
                if (x==a.current || !(dest[i]==x)) continue;
                for (size_t j=i+1;j<agents.size();++j) {
                    const auto& b=agents[j];
                    if (target && target->second!=b.droplet) continue;
                    const auto y=b.candidates.at(0).destination;
                    if (y==b.current || dest[j]==y || geometry.separated(x,y)) continue;
                    ++competing;
                    if (!(dest[i]==before[i]) || !(dest[j]==before[j])) {
                        ++protectedPairs;
                        continue;
                    }
                    const auto e=conflict::alternate(tick,agents,geometry,dest,i,j);
                    if (!e) continue;
                    if (target) {
                        choices.push_back(*e);
                        dest[i]=e->fallback1;
                        dest[j]=e->preferred2;
                        ++swaps;
                        return;
                    }
                    choices.push_back(*e);
                }
            }
        };
    }
};

int arrival(const impact::Timeline& log,int id) {
    auto it=log.routes.find(id);
    return it==log.routes.end()?0:it->second.arrival;
}

void arrivals(std::ostream& out,const impact::Timeline& log,int n) {
    for (int id=1;id<=4*n;++id) out << (id==1?"":" ") << arrival(log,id);
}

void distances(std::ostream& out,const Trial& base,int n,int tick,int id,Point from) {
    const auto& log=base.result.log;
    const auto& r=log.routes.at(id);
    require(r.issued<=tick && (!r.arrival || r.arrival>=tick),"inactive contender");
    out << priority_check::distance(from,r.target) << ',';
    if (id>2*n) {
        out << -1;
        return;
    }
    const int peer=id%2?id+1:id-1;
    const auto& partner=log.routes.at(peer);
    require(partner.issued<=tick,"partner not yet assigned");
    // Only the partner's pre-command position is used. Already arrived means zero remaining.
    const auto& moves=base.result.history.pulses.at(tick-1).moves;
    auto it=std::find_if(moves.begin(),moves.end(),[peer](const auto& m){return m.droplet==peer;});
    if (it==moves.end()) {
        require(partner.arrival>0 && partner.arrival<=tick,"unobserved partner");
        out << 0;
    } else out << priority_check::distance(it->from,partner.target);
}

// Compact trajectory archive. A dot represents an actual wait, not a missing command.
void archive(std::ostream& out,const Case& c,int index,const Trial& trial) {
    const auto& log=trial.result.log;
    const int count=4*c.input.count;
    std::vector<Point> starts(count+1);
    std::vector<std::string> paths(count+1);
    for (const auto& pulse:trial.result.history.pulses) {
        for (const auto& move:pulse.moves) {
            auto& path=paths.at(move.droplet);
            if (path.empty()) starts[move.droplet]=move.from;
            path+=branch_trace::symbol(move);
        }
    }
    out << c.prefix(index?'S':'R') << index << ',' << log.finish << ',';
    if (log.finish>0) {
        for (int id=1;id<=count;++id) {
            const auto& r=log.routes.at(id);
            const auto& path=paths[id];
            const Point p=path.empty()?r.target:starts[id];
            require(int(path.size())==r.moved+r.idle,"incomplete movement trace");
            if (id>1) out << ' ';
            out << r.issued << '/' << p.x << '/' << p.y << '/' << r.arrival << '/'
                << r.target.x << '/' << r.target.y << '/' << path;
        }
    }
    out << '\n';
}

void process(const Case& c,std::ostream& inputs,std::ostream& events,std::ostream* paths=nullptr,
             bool earlyInputs=false) {
    const int n=c.input.count;
    Probe scan;
    const Trial base(c,'B',scan.hook(),scan.original());
    const Trial plain(c,'B');
    if (earlyInputs) {
        auto& choices=scan.choices;
        choices.erase(std::remove_if(choices.begin(),choices.end(),[n](const Event& e) {
            return e.step>20 || e.first>2*n || e.second>2*n;
        }),choices.end());
    }
    if (paths) archive(*paths,c,0,base);
    dependency_trials::match(base.result.history,plain.result.history);
    require(base.modules==plain.modules && base.result.log.finish==plain.result.log.finish,
            "observation changed baseline");
    inputs << c.prefix('R') << n << ',' << base.result.log.finish << ',' << scan.competing << ','
           << scan.protectedPairs << ',' << scan.choices.size() << ',';
    arrivals(inputs,base.result.log,n);
    inputs << '\n';
    int index=0;
    for (const auto& e:scan.choices) {
        Probe intervention;
        intervention.target=&e;
        const Trial alt(c,'B',intervention.hook(),intervention.original());
        require(intervention.swaps==1 && alt.modules==base.modules,"invalid order replay");
        conflict_trials::checkChange(base.result.history,alt.result.history,e);
        if (paths) archive(*paths,c,index+1,alt);
        events << c.prefix('S') << ++index << ',' << e.step << ',' << e.first << ',' << e.second << ',';
        distances(events,base,n,e.step,e.first,e.from1);
        events << ',';
        distances(events,base,n,e.step,e.second,e.from2);
        for (auto p:{e.from1,e.from2,e.preferred1,e.fallback2,e.fallback1,e.preferred2})
            events << ',' << p.x << '/' << p.y;
        events << ',' << alt.result.log.finish << ',';
        arrivals(events,alt.result.log,n);
        events << '\n';
    }
}

void validateChoice(const Path& root) {
    std::map<std::pair<std::string,std::string>,Event> locked;
    std::ifstream in(root/"locked.txt");
    std::string layout,level;
    Event e{};
    while (in>>layout>>level>>e.step>>e.first>>e.second)
        require(locked.emplace(std::make_pair(layout,level),e).second,"duplicate locked wire");
    require(in.eof() && locked.size()==128,"incomplete locked choices");
    auto batch=swap_inputs::batch("order");
    wave_trials::checkInputs(root/"order",batch);
    for (auto& c:batch) {
        auto& x=c.input;
        const int index=std::stoi(x.name.substr(x.name.find('_')+1));
        const int draw=std::stoi(x.variant.substr(4));
        std::mt19937 random(36700000+100000*x.count+10*index+draw);
        std::bernoulli_distribution good(0.7);
        x.variant="hold"+std::to_string(draw);
        for (auto& outcome:x.outcomes) outcome=good(random)?'O':'W';
    }
    std::ofstream manifest(root/"hold_inputs.csv"),out(root/"validation.csv");
    manifest << detour_trials::manifest(batch);
    out << "layout,variant,level,method,tick,a,b,first_detect,swaps,R,S\n";
    for (const auto& c:batch) {
        const auto& target=locked.at({c.input.name,c.level});
        const Trial base(c,'B');
        Probe probe;
        probe.target=&target;
        const Trial test(c,'B',probe.hook(),probe.original());
        const int n=c.input.count;
        int cutoff=501;
        for (int d=2*n+1;d<=3*n;++d) {
            const int at=arrival(base.result.log,d);
            if (at>0) cutoff=std::min(cutoff,at);
        }
        require(target.step<cutoff && base.modules==test.modules,"invalid validation prefix");
        if (probe.swaps) {
            require(probe.swaps==1,"extra intervention");
            conflict_trials::checkChange(base.result.history,test.result.history,probe.choices.at(0));
        } else dependency_trials::match(base.result.history,test.result.history);
        out << c.prefix('L') << target.step << ',' << target.first << ',' << target.second
            << ',' << cutoff << ',' << probe.swaps << ',' << base.result.log.finish << ','
            << test.result.log.finish << '\n';
    }
    manifest.flush();
    out.flush();
    require(manifest.good() && out.good(),"validation write error");
}

void run(const Path& root,const std::string& mode) {
    if (mode=="validate") {
        delay_pilot::timelineEnabled=true;
        validateChoice(root);
        delay_pilot::timelineEnabled=false;
        return;
    }
    if (mode=="freeze") {
        swap_inputs::freezeGroup(root,"order");
        return;
    }
    if (mode=="freeze-screen") {
        swap_inputs::freezeGroup(root,"screen");
        return;
    }
    if (mode=="freeze-look") {
        swap_inputs::freezeGroup(root,"look");
        return;
    }
    const bool capture=mode=="order" || mode=="screen";
    const bool early=mode=="look";
    require(capture || early || mode=="run","unknown order study");
    conflict_trials::verifySwap();
    const auto batch=swap_inputs::batch(capture || early?mode:"order");
    const auto dir=capture || early?root/mode:root;
    wave_trials::checkInputs(capture || early?dir:root/"order",batch);
    std::ofstream inputs(dir/"baseline.csv"),events(dir/"events.csv"),paths;
    if (capture) {
        paths.open(dir/"paths.csv");
        paths << "layout,variant,level,method,index,finish,routes\n";
    }
    inputs << "layout,variant,level,method,n,finish,competing,protected,choices,arrivals\n";
    events << "layout,variant,level,method,index,tick,a,b,dist_a,peer_a,dist_b,peer_b,"
              "from_a,from_b,base_a,base_b,alt_a,alt_b,finish,arrivals\n";
    delay_pilot::timelineEnabled=true;
    int done=0;
    for (const auto& c:batch) {
        process(c,inputs,events,capture?&paths:nullptr,early);
        if (++done%32==0) {
            inputs.flush();
            events.flush();
            if (capture) {
                paths.flush();
                require(paths.good(),"trace write error");
            }
            require(inputs.good() && events.good(),"order output error");
            std::cout << done << "/" << batch.size() << " complete" << std::endl;
        }
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace order_trials
