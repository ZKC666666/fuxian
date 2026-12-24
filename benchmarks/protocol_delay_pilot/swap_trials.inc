namespace swap_trials {
using namespace impact_trials;
using namespace swap_policy;
using preview_audit::Case;
using preview_audit::Path;
using site_preview::series;
using Recovery=cycle_trials::SoloRecovery<cycle_recovery::PeriodDetector<24>>;

// All first-wave droplets start on the boundary. No operation can start before
// the shorter of the two candidates' first possible paired arrivals.
Forecast predict(const Wave& wave,DropletPositions pos,Config cfg,int depth,RoutingMode mode) {
    Forecast signal;
    Recovery recovery{true,1};
    int tick=0;
    cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assigned) {
        recovery.act(tick+2,r,agents,assigned);
    };
    PreviewScope isolated(hook);
    Router router(cfg.side,cfg.side,pos,2,CostFieldMode::WaitForLatest,1,
                  PairRecoveryMode::OnRepetition,mode);
    router.recordIdleStep();
    require(router.addTasks(wave.tasks).empty(),"unexpected arrival at boundary");
    router.setBlockages({});
    router.setUpcomingBlockages(wave.sites);
    std::map<int,int> arrivals;
    for (tick=1;tick<=depth;++tick) {
        router.prepareUpcomingCrossings();
        auto moves=router.planStep();
        signal.pibtSteps+=router.usedPibtLastStep();
        signal.inheritances+=router.pibtLastStep().inheritances;
        signal.backtracks+=router.pibtLastStep().backtracks;
        for (const auto& transfer:router.transfersLastStep()) {
            ++signal.transfers;
            for (const auto& m:moves) if (m.droplet==transfer.receiver && m.to==transfer.proposed)
                ++signal.applied;
        }
        std::vector<MoveFeedback> feedback;
        for (const auto& m:moves) feedback.push_back({m.droplet,m.to});
        for (const auto& arrival:router.applyFeedback(feedback)) arrivals[ arrival.droplet ]=tick;
        signal.commands.push_back(std::move(moves));
    }
    signal.searches=router.detourSearches();
    std::vector<int> estimate;
    for (const auto& task:wave.tasks) {
        const int id=task.droplet;
        estimate.push_back(arrivals.count(id)?arrivals.at(id):
            depth+swap_policy::distance(pos.at(id),task.target));
    }
    signal.score=batchScore(wave,cfg,estimate);
    return signal;
}

void score(Decision& d,const DropletPositions& pos,Config cfg,char method) {
    const auto evaluate=[&](const Wave& wave) {
        Forecast f;
        if (method=='C') f.score=congestion(wave,pos,cfg,d.depth);
        else f=predict(wave,pos,cfg,d.depth,
                       method=='D'?RoutingMode::ProtocolHybrid:RoutingMode::ProtocolEarly);
        return f;
    };
    d.original=evaluate(d.base);
    d.alternative=evaluate(d.other);
    d.accept=d.alternative.score<d.original.score;
}

Pair select(Decision& d,const DropletPositions& pos,Config cfg,char method) {
    d.base.validate(pos);
    d.pair=propose(d.base,pos,cfg);
    d.other=d.base;
    if (d.pair==unchanged) return unchanged;
    d.other.exchange(d.pair);
    d.other.validate(pos);
    d.depth=std::min(horizon(d.base,pos),horizon(d.other,pos));
    require(d.depth>0,"invalid preview length");
    d.accept=true;
    if (method!='B') score(d,pos,cfg,method);
    return d.accept?d.pair:unchanged;
}

using StepObserver=std::function<void(int,const std::vector<PibtAgent>&,PibtAssignment&)>;

struct Trial {
    site_probe::Timing clock;
    swap_timing::Stats stats;
    Decision decision;
    Measurement result;
    std::vector<int> modules;

    Trial(const Case& c,char method,const StepObserver& observe={},
          const StepObserver& beforeRecovery={},Recovery::Choice* onPlan=nullptr,
          preview_audit::Options options={},const cycle_probe::Hook& examine={},
          std::vector<long long>* routingSamples=nullptr) {
        clock.routingSamples=routingSamples;
        const Config config{c.input.side,c.input.review};
        if (method!='A') clock.firstPair=[&,config,method](const auto& tasks,const auto& pos,const auto& sites) {
            decision.base={tasks,sites};
            return select(decision,pos,config,method);
        };
        Recovery recovery{true,1};
        recovery.inspect=onPlan;
        cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assignment) {
            if (beforeRecovery) beforeRecovery(clock.tick,agents,assignment);
            recovery.act(clock.tick,r,agents,assignment);
            if (observe) observe(clock.tick,agents,assignment);
            if (examine) examine(r,agents,assignment);
        };
        cycle_probe::Scope scope(&hook,nullptr);
        preview_score::Selector placer{'B',config.side,config.review};
        struct Reset {
            ~Reset() {swap_timing::active=nullptr;}
        } reset;
        swap_timing::active=&stats;
        result=preview_audit::simulate(c.input,placer,clock,options);
        clock.firstPair={};
        clock.currentDag=nullptr;
        require(clock.firstWave.size()==2*c.input.count,"missing initial placement");
        for (size_t i=0;i<clock.firstWave.size();i+=2) {
            require(clock.firstWave[i]==clock.firstWave[i+1],"split pair");
            modules.push_back(clock.firstWave[i]);
        }
    }
};

void checkPrediction(const Forecast& f,const Run& history) {
    for (size_t i=0;i<f.commands.size();++i) {
        const auto& trial=f.commands[i];
        const auto& real=history.pulses.at(i+2).moves;
        require(std::equal(trial.begin(),trial.end(),real.begin(),real.end(),sameMove),
                "preview did not reproduce first-wave commands");
    }
}

struct Output {
    std::ofstream runs,signals;
    explicit Output(const Path& dir):runs(dir/"runs.csv"),signals(dir/"signals.csv") {
        runs<<"layout,variant,level,method,finish,eligible,accept,i,j,base,swap,chosen,cycles_ns,"
              "placement_ns,plan_ns,field_ns,wait_ns,pibt_ns,bfs_ns\n";
        signals<<"layout,variant,level,method,depth,original,alternative,accepted,pibt_steps,"
                 "transfers,applied,inheritances,backtracks,searches\n";
    }

    void signal(const Case& c,char m,const Decision& d) {
        const auto& a=d.original;
        const auto& b=d.alternative;
        signals<<c.prefix(m)<<d.depth<<','<<a.score<<','<<b.score<<','<<d.accept<<','
               <<a.pibtSteps+b.pibtSteps<<','<<a.transfers+b.transfers<<','<<a.applied+b.applied<<','
               <<a.inheritances+b.inheritances<<','<<a.backtracks+b.backtracks<<','
               <<a.searches+b.searches<<'\n';
    }

    void save(const Case& c,char m,const Trial& trial,const Trial& a,const Trial& b) {
        const auto& d=trial.decision;
        auto pair=b.decision.pair;
        const auto& t=trial.clock;
        const auto& stats=trial.stats;
        runs<<c.prefix(m)<<trial.result.log.finish<<','<<(pair!=unchanged)<<','<<d.accept<<','
            <<pair.first<<','<<pair.second<<',';
        series(runs,a.modules); runs<<',';
        series(runs,b.modules); runs<<',';
        series(runs,trial.modules); runs<<',';
        series(runs,t.cycles); runs<<',';
        series(runs,t.placement);
        runs<<','<<t.choiceNs<<','<<stats.field_ns<<','<<stats.wait_ns<<','
            <<stats.pibt_ns<<','<<stats.bfs_ns<<'\n';
    }
};

void compare(const Case& c,int start,Output& out) {
    std::map<char,Trial> samples;
    for (int i=0;i<4;++i) {
        const char m="ABCD"[(start+i)%4];
        samples.try_emplace(m,c,m);
    }
    const auto& a=samples.at('A');
    const auto& b=samples.at('B');
    checkPrefix(a.result.history,b.result.history,2);
    if (!b.decision.accept) dependency_trials::match(a.result.history,b.result.history);
    for (const auto& [method,sample]:samples) {
        if (method=='C' || method=='D') {
            const auto& d=sample.decision;
            require(d.pair==b.decision.pair,"different candidates");
            dependency_trials::match((d.accept?b:a).result.history,sample.result.history);
            if (b.decision.accept) out.signal(c,method,d);
        }
        out.save(c,method,sample,a,b);
    }
    if (b.decision.accept) {
        const auto& d=samples.at('D').decision;
        checkPrediction(d.original,a.result.history);
        checkPrediction(d.alternative,b.result.history);
        // Offline-only ablation. The input to the scorer contains no outcomes.
        Decision shadow;
        shadow.depth=d.depth;
        shadow.base=d.base;
        shadow.other=d.other;
        score(shadow,a.result.history.pulses.at(1).positions,{c.input.side,c.input.review},'X');
        out.signal(c,'X',shadow);
    }
    require(out.runs.good() && out.signals.good(),"swap data write failed");
}

void run(const Path& root,const std::string& group) {
    const bool smoke=group=="smoke";
    const std::string name=smoke?"dense":group;
    const auto batch=swap_inputs::batch(name);
    std::ifstream frozen(root/name/"inputs.csv");
    std::ostringstream data;
    data<<frozen.rdbuf();
    require(data.str()==detour_trials::manifest(batch),"swap inputs not frozen");
    std::filesystem::create_directories(root/group);
    Output out(root/group);
    int count=0,previous=0;
    delay_pilot::timelineEnabled=true;
    for (const auto& c:batch) {
        if (previous!=c.input.count) {
            previous=c.input.count;
            std::cout<<group<<" n="<<previous<<std::endl;
            for (char m:std::string("ABCD")) Trial(c,m);
        }
        compare(c,count++,out);
        if (smoke && count==8) break;
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace swap_trials
