namespace impact_trials {
namespace flow = dmf::review_flow;
using impact::Timeline;
using impact::Pause;

struct Input {
    std::string name, variant;
    int count, side, modules, handoff;
    bool review;
    std::map<std::string,Point> ports;
    std::string outcomes;
    std::vector<std::string> branches() const {
        std::vector<std::string> values;
        for (char x : outcomes) values.push_back(x=='O' ? "output" : "waste");
        return values;
    }
};

struct FlowState {
    std::vector<flow::Site> sites;
    flow::Result result;
    bool merged = false;

    void advance(DynamicDag& dag, const Input& input, Timeline& timeline, int step) {
        if (merged) return;
        result.steps = step;
        const auto previous = sites;
        flow::advanceSites(dag,sites,input.outcomes,result);
        for (int i=0; i<input.count; ++i) {
            if (previous[i].stage!=flow::SiteStage::Discarding || sites[i].attempt==previous[i].attempt)
                continue;
            for (auto op : {"dispense_a","dispense_b"}) {
                auto id = dag.operationFor(sites[i].block,flow::siteName(op,i));
                for (auto waste : {"waste_a","waste_b"})
                    timeline.operations[id].gates.insert(dag.operationFor(previous[i].block,waste));
            }
        }
        std::vector<int> entries;
        std::set<int> checks;
        for (int i=0; i<input.count; ++i) {
            const auto& site = sites[i];
            if (site.stage!=flow::SiteStage::Accepted) return;
            entries.insert(entries.end(),site.accepted.begin(),site.accepted.end());
            checks.insert(dag.operationFor(site.block,flow::siteName("check",i)));
        }
        const int block = dag.activateReadyBlock("merge",std::move(entries));
        for (int i=0; i<input.count; ++i)
            timeline.operations[dag.operationFor(block,flow::siteName("mix",i))].gates = checks;
        merged = true;
    }
};

std::string typeName(OperationType type) {
    switch (type) {
        case OperationType::Mix: return "mix";
        case OperationType::Detect: return "detect";
        case OperationType::Dispense: return "dispense";
        case OperationType::Output: return "output";
        case OperationType::Waste: return "waste";
        default: throw std::logic_error("unsupported operation");
    }
}

struct Files {
    std::ofstream runs, ops, routes;
    std::function<void(const Router&,int,int,StallObserver::Wait)> onWait;
    int serial = 0;
    Files() = default;
    explicit Files(const std::filesystem::path& dir)
        : runs(dir/"runs.csv"), ops(dir/"operations.csv"), routes(dir/"routes.csv") {
        runs << "run,layout,variant,method,n,handoff,outcomes,drop,at,pause,withheld,finish,op_count,route_count\n";
        ops << "run,op,block,name,type,ready,placed,arrived,start,finish,duration,module,held,output_wait,gates\n";
        routes << "run,drop,producer,op,issued,first_move,arrived,moved,idle,ordered_wait,queue,current,history,planned,other,x,y\n";
    }
    void save(const Input& in, const char* method, Pause pause, const Timeline& log, const DynamicDag& dag) {
        if (!runs.is_open()) return;
        ++serial;
        runs << serial << ',' << in.name << ',' << in.variant << ',' << method << ',' << in.count
             << ',' << in.handoff << ',' << in.outcomes << ',' << pause.drop << ',' << pause.at << ','
             << pause.length << ',' << log.withheld << ',' << log.finish << ',' << log.operations.size()
             << ',' << log.routes.size() << '\n';
        for (const auto& [id,t] : log.operations) {
            const auto& instance = dag.operation(id);
            ops << serial << ',' << id << ',' << dag.blockName(instance.block_instance) << ','
                << instance.spec_id << ',' << typeName(dag.operationType(id)) << ',' << t.ready << ','
                << t.placed << ',' << t.lastArrival << ',' << t.start << ',' << t.finish << ','
                << t.duration << ',' << t.module << ',' << t.held << ',' << t.outputWait << ',';
            for (int g : t.gates) ops << (g==*t.gates.begin() ? "" : " ") << g;
            ops << '\n';
        }
        for (const auto& [d,t] : log.routes) {
            routes << serial << ',' << d << ',' << log.producers.at(d) << ',' << t.operation << ','
                   << t.issued << ',' << t.firstMove << ',' << t.arrival << ',' << t.moved << ','
                   << t.idle;
            for (int count : (log.reasons.count(d) ? log.reasons.at(d) : std::array<int,6>{}))
                routes << ',' << count;
            routes << ',' << t.target.x << ',' << t.target.y << '\n';
        }
    }
};

struct Measurement {
    Timeline log;
    Run history;
    BypassStats bypass{};
    int searches=0;
};

Measurement measure(const Input& in, const YieldArm& method, Pause pause, Files& files,
                    const Measurement* base=nullptr, priority_check::Recorder* recorder=nullptr,
                    conflict::Trial* trial=nullptr, blockage::Probe* probe=nullptr,
                    dependency::Snapshot* snapshot=nullptr,
                    std::vector<std::pair<int,PriorityTransfer>>* transfers=nullptr,
                    task_priority::Trial* ranking=nullptr) {
    const bool review=in.review;
    const int n=in.count, edge=in.side-1;
    DynamicDag dag(review ? flow::makeProtocol(n) : paper::makeProtocol({in.side,in.modules,n}));
    const auto start = dag.activateStart({});
    FlowState state;
    if (review) state.sites.assign(n, flow::Site{start});
    DropletPositions positions, previous;
    UpperLayer upper(dag,VirtualChip(in.modules,in.modules,3,in.side,in.side),
        {{OperationType::Dispense,{1,1,1}},{OperationType::Mix,{3,3,review?29:3}},
         {OperationType::Detect,{3,3,review?8:2}}},positions,
        {{OperationType::Output,{edge,0}},{OperationType::Waste,{0,edge}}},in.ports);
    Router router(in.side,in.side,positions,2,CostFieldMode::WaitForLatest,1,
                  PairRecoveryMode::OnRepetition,RoutingMode::ProtocolPibt);
    Measurement result;
    auto& log=result.log;
    auto hook=trial ? trial->bind(review,edge,router,positions,dag,upper,log) : conflict::Hook{};
    const conflict::Scope active(hook);
    auto rankHook=ranking ? ranking->bind(review,edge,router,positions,dag,upper,log) : conflict::OrderHook{};
    const conflict::OrderScope rankScope(rankHook);
    const auto outcomes=review ? std::map<std::string,CompletionFeedback>{} : paper::feedbackFor(in.branches());
    int next=1;
    ExecutionLoop loop(dag,upper,router,[&](int id) {
        if (!review) {
            auto found=outcomes.find(dag.operation(id).spec_id);
            return found==outcomes.end() ? CompletionFeedback{} : found->second;
        }
        if (dag.operationType(id)==OperationType::Detect) return CompletionFeedback{{next++,next++},{}};
        if (dag.operationType(id)==OperationType::Waste) return CompletionFeedback{};
        return CompletionFeedback{{next++},{}};
    },[&](const MoveCommand& m,int step){
        if (recorder) recorder->snapshot(step,review,edge,router,positions,dag,upper,log);
        if (probe) probe->record(router,positions,step);
        if (snapshot) snapshot->capture(router,step);
        if (!site_probe::timer && m.from==m.to) {
            const auto reason=StallObserver::waitReason(router,m.droplet);
            if (files.onWait) files.onWait(router,step,m.droplet,reason);
            ++log.reasons[m.droplet].at(static_cast<size_t>(reason));
        }
        return pause.observe(m,step,log);
    });
    for (int step=1; step<=500; ++step) {
        if (decision_probe::current) decision_probe::current->step=step;
        if (wait_probe::active) wait_probe::active->tick=step;
        if (cycle_probe::audit) cycle_probe::audit->tick=step;
        if (ranking) ranking->step=step;
        if (step==in.handoff+1) StallObserver::activate(router,method.mode,method.order);
        const auto before=positions;
        if (probe) probe->before(router,step);
        if (trial) {
            trial->step=step;
            delay_pilot::routingNs=-1;
        }
        auto* timing=site_probe::timer;
        if (timing) {
            if (timing->routingSamples) delay_pilot::routingNs=-1;
            timing->tick=step;
            timing->previous=&previous;
            timing->live=&StallObserver::liveTasks(router);
            timing->currentDag=&dag;
        }
        const auto startStep=timing ? site_probe::Clock::now() : site_probe::Clock::time_point{};
        const auto report=loop.step();
        if (timing) {
            timing->cycles.push_back(site_probe::elapsed(startStep));
            if (timing->routingSamples && delay_pilot::routingNs>=0)
                timing->routingSamples->push_back(delay_pilot::routingNs);
            if (step==3) for (const auto& t:report.routing_tasks)
                timing->firstWave.push_back(t.module_id);
        }
        if (transfers && !report.moves.empty()) {
            for (size_t i=0;i<report.moves.size();++i)
                require(report.moves[i].to==report.observed.at(i).observed,"unexpected fault in ideal run");
            for (const auto& event:router.transfersLastStep()) transfers->emplace_back(step,event);
        }
        if (trial && delay_pilot::routingNs>=0) trial->times.push_back(delay_pilot::routingNs);
        auditMoves(before,previous,report,in.side);
        previous=before;
        log.record(report,dag,upper);
        if (!base || step<=pause.at)
            result.history.pulses.push_back({report.moves,positions,report.started,report.completed});
        if (review) {
            const auto begin=timing ? site_probe::Clock::now() : site_probe::Clock::time_point{};
            state.advance(dag,in,log,step);
            if (timing) timing->cycles.back()+=site_probe::elapsed(begin);
        }
        if ((!review || state.merged) && loop.allDone()) {
            const int failures=static_cast<int>(std::count(in.outcomes.begin(),in.outcomes.end(),'F'));
            const int expectedOps=review ? 4*n+5*failures : 5*n;
            require(int(log.operations.size())==expectedOps && int(dag.operationCount())==expectedOps &&
                    int(log.routes.size())==4*(n+failures) && int(positions.size())==(review?n:0),
                    "incorrect end state");
            for (const auto& [d,r] : log.routes) require(r.arrival>0,"unfinished route");
            if (review) {
                require(state.result.retries==failures && state.result.checks==n+failures,"retry mismatch");
            } else {
                for (int i=0; i<n; ++i)
                    require(dag.operationType(log.routes.at(3*n+1+i).operation)==
                            (in.outcomes[i]=='O'?OperationType::Output:OperationType::Waste),"wrong branch");
            }
            log.finish=step;
            break;
        }
    }
    if (base) {
        checkPrefix(base->history,result.history,pause.at-1);
        const auto& a=base->history.pulses.at(pause.at-1).moves;
        const auto& b=result.history.pulses.at(pause.at-1).moves;
        require(std::equal(a.begin(),a.end(),b.begin(),b.end(),sameMove),"different injection command");
        require(log.heldTicks==pause.length && log.withheld>0,"pause was not applied");
    }
    files.save(in,method.name,pause,log,dag);
    if (ranking && ranking->record) ranking->record->trace(log,dag);
    result.bypass=router.bypassStats();
    result.searches=router.detourSearches();
    return result;
}

constexpr YieldArm ordered{"ordered",RoutingMode::ProtocolSolo,YieldOrder::LowerFirst};
constexpr YieldArm joint{"cross",RoutingMode::ProtocolCross};
constexpr YieldArm independent{"solo",RoutingMode::ProtocolSolo};

Measurement sweep(const Input& in, Files& files, bool smoke) {
    auto base=measure(in,ordered,{},files);
    std::cout << in.name << ' ' << in.variant << " finish " << base.log.finish << std::endl;
    if (base.log.finish>0) {
        for (const auto& [drop,r] : base.log.routes) {
            if (!r.firstMove) continue;
            for (int k : {1,5,10}) measure(in,ordered,{drop,r.firstMove,k},files,&base);
            if (smoke) break;
        }
    }
    return base;
}

void run(const std::filesystem::path& folder, bool smoke) {
    std::filesystem::create_directories(folder);
    delay_pilot::timelineEnabled=true;
    Files files(folder);
    const std::map<int,int> switches{{20,16},{30,16},{50,15},{69,53},{75,15},{112,9},{118,9}};
    const std::map<int,int> selected{{50,9},{69,2},{75,1},{112,27},{118,9}};
    const auto swaps=loadOrderedCases("survey/swap/inputs.csv",{20,30,50,69,75,112,118});
    for (const auto& c : swaps) {
        Input input{"swap"+std::to_string(c.id),"original",c.cfg.groups,c.cfg.chip_side,
                    c.cfg.modules_per_side,switches.at(c.id),false,c.input.ports,{}};
        for (const auto& x : c.branches) input.outcomes += x=="output"?'O':'W';
        auto base=sweep(input,files,smoke);
        const auto cross=measure(input,joint,{},files);
        checkPrefix(base.history,cross.history,input.handoff);
        if (selected.count(c.id)==0) {
            auto solo=measure(input,independent,{},files);
            checkPrefix(base.history,solo.history,input.handoff);
            continue;
        }
        // Flip only the branch of the group containing the lower-ID blocked input.
        const int group=(selected.at(c.id)-1)/2;
        input.variant="flip"+std::to_string(group);
        auto& x=input.outcomes[group];
        x=x=='O'?'W':'O';
        const auto flipped=sweep(input,files,smoke);
        const auto detect=base.log.producers.at(3*input.count+group+1);
        checkPrefix(base.history,flipped.history,base.log.operations.at(detect).finish);
        const auto alt=measure(input,joint,{},files);
        checkPrefix(flipped.history,alt.history,input.handoff);
    }
    for (int n : {9,15,25}) {
        auto cfg=paper::caseForGroups(n).value();
        Input in{"default"+std::to_string(n),"original",n,cfg.chip_side,cfg.modules_per_side,0,
                 false,paper::sourcePorts(cfg),{}};
        for (const auto& s : paper::outcomesFor(cfg,70,1600)) in.outcomes+=s=="output"?'O':'W';
        sweep(in,files,smoke);
    }
    const flow::Configuration cfg{30,2,1,4};
    Input review{"review12","pass",cfg.sites(),30,cfg.modulesPerSide(),0,true,
                 flow::inletPositions(cfg),std::string(cfg.sites(),'P')};
    const auto pass=sweep(review,files,smoke);
    for (int site : {0,1}) {
        auto retry=review;
        retry.variant="retry"+std::to_string(site);
        retry.outcomes[site]='F';
        const auto again=sweep(retry,files,smoke);
        checkPrefix(pass.history,again.history,pass.log.operations.at(3*site+3).finish);
    }
    files.ops.flush(); files.routes.flush(); files.runs.flush();
    require(files.ops.good() && files.routes.good() && files.runs.good(),"impact output failed");
    delay_pilot::timelineEnabled=false;
}
} // namespace impact_trials
