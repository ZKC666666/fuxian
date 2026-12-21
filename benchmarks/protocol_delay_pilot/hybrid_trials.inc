namespace hybrid_trials {
using namespace impact_trials;
using inheritance_trials::Report;
using inheritance_trials::Events;

constexpr std::array<YieldArm,4> arms{{
    inheritance_trials::methods[0],independent,inheritance_trials::methods[2],
    {"hybrid",RoutingMode::ProtocolHybrid}
}};

void stationaryControl(Report& out) {
    for (auto arm:arms) {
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
        if (arm.mode==RoutingMode::ProtocolHybrid)
            require(finish==8 && r.bypassStats().immediateFound==1,"missed immediate bypass");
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

void compare(const Input& input,Report& out,std::ostream& decisions) {
    const auto prefix=input.name+","+input.variant;
    std::array<Run,arms.size()> reference;
    for (int round=0;round<=4;++round) for (size_t j=0;j<arms.size();++j) {
        const auto index=(j+round)%arms.size();
        const auto& arm=arms[index];
        conflict::Trial timer{conflict::Mode::Baseline};
        Files none;
        Events events;
        auto result=measure(input,arm,{},none,nullptr,nullptr,&timer,nullptr,nullptr,&events);
        if (round==0) {
            reference[index]=std::move(result.history);
            continue;
        }
        dependency_trials::match(reference[index],result.history);
        if (index<2) require(events.empty(),"unexpected priority transfer");
        out.timing(prefix+","+std::to_string(input.count)+","+arm.name,round,result.log.finish,timer.times);
        if (round!=1) continue;
        const auto& b=result.bypass;
        if (arm.mode==RoutingMode::ProtocolHybrid) {
            out.trace(prefix,result.history,events);
            require(b.immediate+b.fallback==result.searches,"missing hybrid search reason");
        }
        decisions<<prefix<<','<<arm.name<<','<<result.searches<<','<<b.immediate<<','
                 <<b.immediateFound<<','<<b.fallback<<','<<b.fallbackFound<<','<<events.size()<<'\n';
    }
}

void run(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    Report out(folder);
    stationaryControl(out);
    historyControl();
    inheritance_trials::runBays(out,arms);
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
                compare(in,out,decisions);
            }
            out.check();
            inputs.flush();
            decisions.flush();
            require(inputs.good() && decisions.good(),"incomplete hybrid records");
            std::cout<<"Verified first layout="<<first<<" groups="<<n<<std::endl;
        }
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace hybrid_trials
