namespace hybrid_trials {
using namespace impact_trials;
using inheritance_trials::Report;
using inheritance_trials::Events;

constexpr std::array<YieldArm,4> arms{{
    inheritance_trials::methods[0],independent,inheritance_trials::methods[2],
    {"hybrid",RoutingMode::ProtocolHybrid}
}};

using Methods=std::array<YieldArm,4>;
constexpr Methods ablation{{
    independent, {"early",RoutingMode::ProtocolEarly},
    {"coordinated",RoutingMode::ProtocolCoordinated}, arms.back()
}};

void stationaryControl(Report& out,const Methods& methods) {
    for (auto arm:methods) {
        DropletPositions positions{{1,{1,2}},{2,{3,2}}};
        auto previous=positions;
        Router r(7,5,positions,2,CostFieldMode::WaitForLatest,1,PairRecoveryMode::OnRepetition,arm.mode);
        r.addTasks({{1,1,{5,2},0}});
        int finish=-1;
        for (int step=1;step<=50 && r.hasTasks();++step) {
            const auto before=positions;
            StepReport pulse;
            pulse.moves=r.planStep();
            require(pulse.moves.size()==1 && r.transfersLastStep().empty(),"grant to stationary droplet");
            const auto m=pulse.moves.front();
            require(m.droplet==1 && m.to.y<5,"stationary control command");
            pulse.observed.push_back({m.droplet,m.to});
            auditMoves(before,previous,pulse,7);
            r.applyFeedback(pulse.observed);
            previous=before;
            require(positions.at(2)==Point{3,2},"stationary droplet displaced");
            out.actions<<"stationary,"<<arm.name<<','<<step<<",1,"<<blockage::cell(m.from)
                       <<','<<blockage::cell(m.to)<<','<<blockage::cell(positions.at(1))<<'\n';
            if (!r.hasTasks()) finish=step;
        }
        if (enablesEarlyBypass(arm.mode))
            require(finish==8 && r.bypassStats().immediateFound==1,"missed immediate bypass");
        else if (arm.mode==RoutingMode::ProtocolSolo || arm.mode==RoutingMode::ProtocolCoordinated)
            require(finish==12 && !r.bypassStats().immediate,"unexpected early bypass");
        std::cout<<"stationary "<<arm.name<<" finish="<<finish<<std::endl;
    }
}

// Once the leading droplet reaches (4,2), only its old cell blocks (2,2).
void historyControl() {
    DropletPositions positions{{1,{1,2}},{2,{3,2}}};
    auto previous=positions;
    Router r(7,5,positions,2,CostFieldMode::WaitForLatest,1,
             PairRecoveryMode::OnRepetition,RoutingMode::ProtocolHybrid);
    r.addTasks({{1,1,{6,2},0},{2,2,{4,2},0}});
    for (int step=1;step<=3;++step) {
        const auto before=positions;
        StepReport pulse;
        pulse.moves=r.planStep();
        for (auto m:pulse.moves) pulse.observed.push_back({m.droplet,m.to});
        auditMoves(before,previous,pulse,7);
        r.applyFeedback(pulse.observed);
        previous=before;
        require(r.transfersLastStep().empty() && r.detourSearches()==0,"false trigger on old position");
        require(positions.at(1)==Point{step==3?2:1,2},"history rule changed");
    }
}

void compare(const Input& input,Report& out,std::ostream& decisions,const Methods& methods) {
    const auto prefix=input.name+","+input.variant;
    std::array<Run,arms.size()> reference;
    for (int round=0;round<=4;++round) for (size_t j=0;j<arms.size();++j) {
        const auto index=(j+round)%arms.size();
        const auto& arm=methods[index];
        conflict::Trial timer{conflict::Mode::Baseline};
        Files none;
        Events events;
        auto result=measure(input,arm,{},none,nullptr,nullptr,&timer,nullptr,nullptr,&events);
        if (round==0) {
            reference[index]=std::move(result.history);
            continue;
        }
        dependency_trials::match(reference[index],result.history);
        if (!enablesPriorityTransfer(arm.mode)) require(events.empty(),"unexpected priority transfer");
        out.timing(prefix+","+std::to_string(input.count)+","+arm.name,round,result.log.finish,timer.times);
        if (round!=1) continue;
        const auto& b=result.bypass;
        if (arm.mode==RoutingMode::ProtocolHybrid) out.trace(prefix,result.history,events);
        if (!enablesEarlyBypass(arm.mode)) require(!b.immediate,"early search leaked into control");
        if (arm.mode!=RoutingMode::ProtocolInherit && arm.mode!=RoutingMode::ProtocolPibt)
            require(b.immediate+b.fallback==result.searches,"missing search reason");
        decisions<<prefix<<','<<arm.name<<','<<result.searches<<','<<b.immediate<<','
                 <<b.immediateFound<<','<<b.fallback<<','<<b.fallbackFound<<','<<events.size()<<'\n';
    }
}

// Detailed snapshots are taken in separate, untimed runs. Include the historical
// no-BFS control only here, never in the four-arm paired comparison.
void replay(const std::filesystem::path& folder) {
    std::ofstream runs(folder/"replay.csv"),frames(folder/"frames.csv"),searches(folder/"searches.csv");
    runs<<"run,layout,variant,method,finish,special,searches,edges\n";
    frames<<"run,step,id,x,y,old_x,old_y,next_x,next_y,gx,gy,wait,cost,right,down,left,up\n";
    searches<<"run,step,id,early,length\n";
    int serial=0;
    for (int n:{12,25}) for (const auto& input:priority_trials::unseen(n,8)) {
        if (input.name!="new12_9" && input.name!="new25_15") continue;
        for (auto arm:{ablation[0],ablation[1],ablation[2],ablation[3],inheritance_trials::methods[2]}) {
            dependency::Snapshot snapshot{frames,++serial};
            snapshot.searches=&searches;
            Files none;
            Events events;
            auto result=measure(input,arm,{},none,nullptr,nullptr,nullptr,nullptr,&snapshot,&events);
            runs<<serial<<','<<input.name<<','<<input.variant<<','<<arm.name<<','<<result.log.finish
                <<','<<snapshot.special<<','<<result.searches<<','<<events.size()<<'\n';
        }
    }
    runs.flush(); frames.flush(); searches.flush();
    require(serial==20 && runs.good() && frames.good() && searches.good(),"incomplete ablation replay");
}

void run(const std::filesystem::path& folder,bool ablate=false) {
    const auto& methods=ablate ? ablation:arms;
    std::filesystem::create_directories(folder);
    Report out(folder);
    stationaryControl(out,methods);
    historyControl();
    inheritance_trials::runBays(out,methods);
    out.check();
    delay_pilot::timelineEnabled=true;
    std::ofstream inputs(folder/"inputs.csv"),decisions(folder/"decisions.csv");
    inputs<<"layout,variant,n,outcomes,ports\n";
    decisions<<"layout,variant,method,searches,immediate,immediate_found,fallback,fallback_found,edges\n";
    for (int first:{0,8}) {
        for (int n:{9,12,15,25}) {
            for (const auto& in:priority_trials::unseen(n,first)) {
                inputs<<in.name<<','<<in.variant<<','<<in.count<<','<<in.outcomes<<',';
                for (const auto& [name,p]:in.ports)
                    inputs<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(p);
                inputs<<'\n';
                compare(in,out,decisions,methods);
            }
            out.check();
            inputs.flush();
            decisions.flush();
            require(inputs.good() && decisions.good(),"incomplete hybrid records");
            std::cout<<"Verified first layout="<<first<<" groups="<<n<<std::endl;
        }
    }
    if (ablate) replay(folder);
    delay_pilot::timelineEnabled=false;
}
} // namespace hybrid_trials
