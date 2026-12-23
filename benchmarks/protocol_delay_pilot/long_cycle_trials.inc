namespace long_cycle {
using namespace impact_trials;
using preview_audit::Case;
using preview_audit::Path;
using site_preview::series;
using cycle_recovery::PeriodDetector;

struct Event {
    int tick,period,mover,length;
    std::vector<int> members,local;
    int changes=0,end=0;
    bool arrived=false;
};

struct Sample {
    site_probe::Timing timing;
    Measurement result;
    int tries=0,changed=0;
    std::vector<Event> events;
};

template<class Detector>
Sample simulate(const Case& c,char site,int prefix,bool trace) {
    Sample out;
    cycle_trials::RetrySolo original{true,1};
    cycle_trials::SoloRecovery<Detector> recovery{true,1};
    preview_score::Selector placement{site,c.input.side,c.input.review};
    cycle_trials::RetrySolo::Choice record=[&](int tick,const Router&,const auto& core,
                                              const auto& local,const auto& plan) {
        out.events.push_back({tick,core.period,plan.mover,int(plan.path.size()),core.ids,local.ids});
    };
    if (trace) recovery.inspect=&record;
    cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assigned) {
        const int tick=out.timing.tick;
        if (tick<=prefix) {
            original.act(tick,r,agents,assigned);
            return;
        }
        const int changed=recovery.changed;
        const int last=recovery.last;
        if (trace && recovery.plan.mover && last+1!=tick) out.events.back().end=last;
        recovery.act(tick,r,agents,assigned);
        if (!trace || out.events.empty()) return;
        auto& e=out.events.back();
        if (e.end) return;
        e.changes+=recovery.changed-changed;
        if (recovery.plan.mover) return;
        e.end=tick;
        if (!e.mover) return;
        const auto goal=StallObserver::liveTasks(r).at(e.mover).target;
        for (size_t i=0;i<agents.size();++i)
            if (agents[i].droplet==e.mover && assigned.destinations[i]==goal) e.arrived=true;
    };
    cycle_probe::Scope scope(&hook,nullptr);
    out.result=preview_audit::simulate(c.input,placement,out.timing);
    require(!original.plan.mover,"prefix splits a cached plan");
    out.tries=recovery.tries;
    out.changed=recovery.changed;
    if (trace) require(out.tries==int(out.events.size()),"lost event");
    return out;
}

Sample trial(const Case& c,char site,char method,int prefix=0,bool trace=false) {
    switch (method) {
    case 'A': return simulate<cycle_recovery::Detector>(c,site,prefix,trace);
    case 'B': return simulate<PeriodDetector<24>>(c,site,prefix,trace);
    case 'C': return simulate<PeriodDetector<48>>(c,site,prefix,trace);
    case 'D': return simulate<cycle_recovery::ProgressDetector>(c,site,prefix,trace);
    default: throw std::logic_error("invalid detector");
    }
}

struct Output {
    std::ofstream runs,events;
    Path dir;

    explicit Output(const Path& folder):runs(folder/"runs.csv"),events(folder/"events.csv"),dir(folder) {
        const std::string key="layout,variant,level,site,method,prefix,";
        runs<<key<<"order,finish,tries,changed,wave,cycles_ns\n";
        events<<key<<"tick,period,core,local,mover,length,end,arrived,changes\n";
    }

    void detail(const Case& c,char site,char method,int prefix,const Sample& sample) {
        for (const auto& e:sample.events) {
            events<<c.prefix(site)<<method<<','<<prefix<<','<<e.tick<<','<<e.period<<',';
            series(events,e.members);
            events<<',';
            series(events,e.local);
            events<<','<<e.mover<<','<<e.length<<','<<e.end<<','<<e.arrived<<','<<e.changes<<'\n';
        }
        const auto id=c.input.name+"_"+c.input.variant+"_"+c.level+"_"+site+"_"+method+"_"+std::to_string(prefix);
        std::ofstream trace(dir/(id+".csv"));
        trace<<"layout,variant,level,site,tick,moves,positions,starts,completions\n";
        preview_audit::trace(c,site,sample.result,trace);
        require(trace.good() && events.good(),"trace write failed");
    }

    void save(const Case& c,char site,char method,int prefix,int order,const Sample& sample) {
        runs<<c.prefix(site)<<method<<','<<prefix<<','<<order<<','<<sample.result.log.finish<<','
            <<sample.tries<<','<<sample.changed<<',';
        series(runs,sample.timing.firstWave);
        runs<<',';
        series(runs,sample.timing.cycles);
        runs<<'\n';
        require(runs.good(),"timing write failed");
    }
};

void focus(const Case& c,Output& output) {
    const char site='B';
    const auto original=trial(c,site,'A');
    require(original.result.log.finish<0,"missing original failure");
    for (int prefix:{0,61}) for (char m:std::string("ABCD")) {
        const auto sample=trial(c,site,m,prefix,true);
        checkPrefix(original.result.history,sample.result.history,prefix);
        output.save(c,site,m,prefix,0,sample);
        output.detail(c,site,m,prefix,sample);
        std::cout<<m<<" prefix="<<prefix<<" finish="<<sample.result.log.finish
                 <<" triggers="<<sample.tries<<" changes="<<sample.changed<<std::endl;
    }
}

void run(const Path& inputs,const Path& root,const std::string& mode) {
    require(mode=="focus" || mode=="normal" || mode=="stress" || mode=="dense","invalid batch");
    const auto name=mode=="focus"?"normal":mode;
    const auto batch=detour_trials::cases(name!="normal",name=="dense",true);
    std::ifstream file(inputs/name/"inputs.csv");
    std::ostringstream frozen;
    frozen<<file.rdbuf();
    require(frozen.str()==detour_trials::manifest(batch),"input mismatch");
    std::filesystem::create_directories(root/mode);
    Output output(root/mode);
    delay_pilot::timelineEnabled=true;
    int index=0,last=0;
    bool found=false;
    const std::string methods="ABCD";
    for (const auto& c:batch) {
        if (mode=="focus") {
            if (c.input.name=="new12_205" && c.input.variant=="draw1" && c.level=="2") {
                focus(c,output);
                found=true;
            }
            continue;
        }
        if (last!=c.input.count) {
            last=c.input.count;
            std::cout<<mode<<" n="<<last<<std::endl;
            for (char m:methods) trial(c,'B',m);
        }
        for (char site:std::string("BC")) {
            std::vector<int> wave;
            for (int j=0;j<4;++j) {
                const auto method=methods[(index+j)%4];
                const auto sample=trial(c,site,method);
                if (!j) wave=sample.timing.firstWave;
                require(wave==sample.timing.firstWave,"initial assignment differs");
                output.save(c,site,method,0,j+1,sample);
                if (sample.result.log.finish<0) {
                    const auto replay=trial(c,site,method,0,true);
                    dependency_trials::match(sample.result.history,replay.result.history);
                    output.detail(c,site,method,0,replay);
                }
            }
            ++index;
        }
    }
    require(mode!="focus" || found,"missing focus case");
    delay_pilot::timelineEnabled=false;
}
} // namespace long_cycle
