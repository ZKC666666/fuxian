namespace reachable_trials {
using namespace impact_trials;

constexpr YieldArm reachable{"reachable",RoutingMode::ProtocolSolo,YieldOrder::Reachable};
constexpr std::array<YieldArm,4> arms{ordered,independent,reachable,joint};

// Both paths initially exist. Close the first corridor, then the second.
// Feed back real (stationary) positions so only the obstacles change.
void checkCorridors() {
    DropletPositions positions{{1,{3,3}},{2,{5,3}}};
    Router r(9,7,positions,2,CostFieldMode::WaitForLatest,1,
             PairRecoveryMode::OnRepetition,RoutingMode::ProtocolPibt);
    StallObserver::activate(r,reachable.mode,reachable.order);
    r.addTasks({{1,1,{7,3},0},{2,2,{1,3},0}});
    std::vector<VirtualModule> walls;
    auto wall=[&](int x) {
        for (int y=0;y<7;++y) walls.push_back({1+x*7+y,{x,y},1});
    };
    auto check=[&](int leader,int waiter) {
        r.setBlockages(walls);
        auto planned=r.planStep();
        require(planned.size()==2,"corridor test: missing command");
        require(StallObserver::orderedPair(r)==std::array<int,2>{leader,waiter},
                "corridor test: wrong order after grid change");
        std::vector<MoveFeedback> feedback;
        for (const auto& m:planned) {
            if (m.droplet==waiter) require(m.from==m.to,"waiter moved");
            feedback.push_back({m.droplet,m.from});
        }
        r.applyFeedback(feedback);
    };
    check(1,2);
    wall(6);
    check(2,1);
    wall(2);
    check(0,0);
    walls.clear();
    check(1,2);
}

void checkIncident(const std::filesystem::path& folder) {
    std::ofstream report(folder/"incident.csv"),trace(folder/"incident_moves.csv");
    report << "variant,method,first_leader,first_waiter,covered_ticks,arrival22,arrival27,finish\n";
    trace << "variant,method,step,id,from,to\n";
    int count=0;
    for (const auto& in:priority_trials::unseen(15)) {
        if (in.name!="new15_2") continue;
        ++count;
        Run baseline;
        for (auto arm:{ordered,reachable}) {
            Files none;
            blockage::Probe probe{};
            conflict::Trial trial{conflict::Mode::RiskPrefix};
            trial.swapLimit=3;
            const auto result=measure(in,arm,{},none,nullptr,nullptr,&trial,&probe);
            require(trial.swaps==3,"missing third swap");
            for (int k=0;k<3;++k) {
                const auto& e=trial.events.at(k);
                require(e.step==9+k && e.first==22 && e.second==27,"changed incident prefix");
            }
            const auto& log=result.log;
            if (arm.order==YieldOrder::LowerFirst) {
                baseline=result.history;
                require(log.finish==-1 && probe.coveredTicks==489,"original timeout not reproduced");
            } else {
                checkPrefix(baseline,result.history,11);
                require(probe.firstPair==std::array<int,2>{27,22} && !probe.coveredTicks &&
                        log.finish>0,"reachable order failed the incident replay");
            }
            const auto prefix=in.variant+","+arm.name+",";
            report << prefix << probe.firstPair[0] << ',' << probe.firstPair[1] << ','
                   << probe.coveredTicks << ',' << log.routes.at(22).arrival << ','
                   << log.routes.at(27).arrival << ',' << log.finish << '\n';
            int step=0;
            for (const auto& pulse:result.history.pulses) {
                ++step;
                for (const auto& m:pulse.moves) if (m.droplet==22 || m.droplet==27)
                    trace << prefix << step << ',' << m.droplet << ',' << blockage::cell(m.from)
                          << ',' << blockage::cell(m.to) << '\n';
            }
        }
    }
    report.flush();
    trace.flush();
    require(count==2 && report.good() && trace.good(),"incident results incomplete");
}

void compare(const Input& in,std::ostream& out) {
    for (int round=0;round<=4;++round) {
        for (size_t offset=0;offset<arms.size();++offset) {
            const auto& arm=arms[(round+offset)%arms.size()];
            Files none;
            blockage::Probe probe{};
            conflict::Trial timer{conflict::Mode::Baseline};
            const auto result=measure(in,arm,{},none,nullptr,nullptr,&timer,&probe);
            if (arm.order==YieldOrder::Reachable)
                require(probe.coveredTicks==0,"waiter covers active leader target");
            out << in.name << ',' << in.variant << ',' << in.count << ',' << round << ','
                << arm.name << ',' << result.log.finish << ',' << probe.pairedTicks << ','
                << probe.coveredTicks << ',' << probe.crossRequests << ',' << timer.times.size() << ',';
            for (size_t i=0;i<timer.times.size();++i) out << (i?" ":"") << timer.times[i];
            out << '\n';
        }
    }
}

void run(const std::filesystem::path& folder) {
    delay_pilot::timelineEnabled=true;
    std::filesystem::create_directories(folder);
    checkCorridors();
    checkIncident(folder);
    std::cout << "Corridors and both matched incident replays passed." << std::endl;
    std::ofstream out(folder/"runs.csv"),inputs(folder/"inputs.csv");
    out << "layout,variant,n,round,method,finish,paired,covered,requests,decisions,times_ns\n";
    inputs << "layout,variant,n,outcomes,ports\n";
    for (int n:{9,12,15,25}) {
        for (const auto& in:priority_trials::unseen(n)) {
            inputs << in.name << ',' << in.variant << ',' << in.count << ',' << in.outcomes << ',';
            for (const auto& [name,p]:in.ports)
                inputs << (name==in.ports.begin()->first?"":" ") << name << '=' << blockage::cell(p);
            inputs << '\n';
            compare(in,out);
            out.flush();
            inputs.flush();
            require(out.good() && inputs.good(),"incomplete benchmark output");
        }
        std::cout << n << " groups completed" << std::endl;
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace reachable_trials
