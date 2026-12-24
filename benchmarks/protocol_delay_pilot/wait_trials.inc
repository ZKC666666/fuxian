namespace wait_trials {
using preview_audit::Case;
using preview_audit::Path;
using wait_probe::Trace;

void events(const Case& c,char m,const Trace& trace,std::ostream& out) {
    out << c.prefix(m);
    bool gap=false;
    for (const auto& e:trace.saved) {
        out << (gap?" ":"") << e.step << '/' << e.id << '/' << e.wait;
        gap=true;
    }
    out << ',';
    gap=false;
    for (const auto& e:trace.checks) {
        out << (gap?" ":"") << e.step << '/' << e.id << '/' << e.wait
            << '/' << e.cycle << '/' << e.immediate << '/' << e.open;
        gap=true;
    }
    out << ',';
    gap=false;
    for (const auto& e:trace.released) {
        out << (gap?" ":"") << e.step << '/' << e.x << '/' << e.y;
        gap=true;
    }
    out << '\n';
}

void replay(const Path& dir,const std::vector<Case>& batch) {
    std::ofstream paths(dir/"history.csv"),audit(dir/"recovery.csv");
    std::ofstream log(dir/"events.csv"),results(dir/"runs.csv");
    paths << "layout,variant,level,method,flip,finish,outcomes,modules,alerts,routes\n";
    audit << "layout,variant,level,method,flip,searches,overrides,bfs,cleared\n";
    log << "layout,variant,level,method,saved,checks,released\n";
    results << "layout,variant,level,method,finish,saves,modules,bfs_count\n";
    for (const auto& c:batch) {
        for (char m:std::string("RK")) {
            wait_probe::Retention memory;
            wait_probe::Scope keep(m=='K'?&memory:nullptr);
            Trace t;
            wait_probe::Observe observe(t);
            const branch_trace::Sample sample(c,'B','O');
            const int finish=sample.trial.result.log.finish;
            results << c.prefix(m) << finish << ',' << memory.saves << ',';
            site_preview::series(results,sample.trial.modules);
            results << ',' << sample.searches.size() << '\n';
            if (finish>0) {
                branch_trace::saveHistory(paths,audit,c,-1,m,sample);
                events(c,m,t,log);
            }
        }
    }
    for (auto* file:{&paths,&audit,&log,&results}) {
        file->flush();
        require(file->good(),"wait trace not saved");
    }
}

void timed(const Path& dir,const std::vector<Case>& batch) {
    std::ofstream data(dir/"timed.csv");
    data << "layout,variant,level,method,round,finish,modules,extra,cycles_ns\n";
    const std::string order="RKE";
    for (int round=0;round<3;++round) {
        int index=round,previous=0;
        for (const auto& c:batch) {
            auto measure=[&](char m,bool warmup) {
                wait_probe::Retention memory;
                memory.restore=m=='E';
                wait_probe::Scope keep(m=='R'?nullptr:&memory);
                const swap_trials::Trial test(c,'B');
                if (warmup) return;
                data << c.prefix(m) << round+1 << ',' << test.result.log.finish << ',';
                site_preview::series(data,test.modules);
                data << ',' << memory.extra << ',';
                site_preview::series(data,test.clock.cycles);
                data << '\n';
            };
            if (previous!=c.input.count) {
                previous=c.input.count;
                for (char m:order) measure(m,true);
            }
            for (int j=0;j<3;++j) measure(order[(index+j)%3],false);
            ++index;
        }
        std::cout << "round " << round+1 << std::endl;
    }
    data.flush();
    require(data.good(),"missing timing measurements");
}

void single(const Path& dir,const std::vector<Case>& batch) {
    std::ifstream list(dir/"selected.txt");
    require(list.good(),"missing diagnostic cases");
    std::ofstream out(dir/"single.csv");
    out << "layout,variant,level,method,tick,drop,extra,restored,arrival,finish\n";
    std::string name,variant,level;
    int tick,id;
    while (list>>name>>variant>>level>>tick>>id) {
        const auto it=std::find_if(batch.begin(),batch.end(),[&](const auto& c) {
            return name==c.input.name && variant==c.input.variant && level==c.level;
        });
        require(it!=batch.end(),"missing single case");
        auto trial=[&](char m,wait_probe::Retention& memory) {
            wait_probe::Scope keep(m=='R'?nullptr:&memory);
            return swap_trials::Trial(*it,'B');
        };
        wait_probe::Retention normal,kept,once;
        once.restore=true;
        once.focusStep=tick;
        once.focusId=id;
        const auto r=trial('R',normal),k=trial('K',kept),s=trial('S',once);
        checkPrefix(k.result.history,s.result.history,tick-1);
        auto at=[&](const auto& t) {
            const auto& moves=t.result.history.pulses.at(tick-1).moves;
            auto move=std::find_if(moves.begin(),moves.end(),[&](const auto& m){return m.droplet==id;});
            require(move!=moves.end(),"no such command");
            return move->to;
        };
        require(!(at(r)==at(k)) && once.extra<=1 && s.modules==k.modules,"invalid single replay");
        out << it->prefix('S') << tick << ',' << id << ',' << once.extra << ',' << (at(r)==at(s))
            << ',' << s.result.log.routes.at(id).arrival << ',' << s.result.log.finish << '\n';
    }
    out.flush();
    require(list.eof() && out.good(),"single intervention file error");
}

void run(const Path& root,const std::string& mode) {
    if (mode=="freeze") {
        swap_inputs::freezeGroup(root,"wait");
        return;
    }
    const auto group=mode=="timed" ? "wait" : mode.substr(0,mode.find('-'));
    require(group=="slack" || group=="wait","unknown wait study mode");
    const auto dir=root/group;
    const auto batch=swap_inputs::batch(group);
    wave_trials::checkInputs(dir,batch);
    delay_pilot::timelineEnabled=true;
    if (mode=="timed") timed(dir,batch);
    else if (mode==group+"-single") single(dir,batch);
    else if (mode==group) replay(dir,batch);
    else throw std::invalid_argument("unknown wait mode");
    delay_pilot::timelineEnabled=false;
}
} // namespace wait_trials
