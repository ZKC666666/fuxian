namespace dependency_trials {
using namespace impact_trials;
using dependency::Snapshot;

void report(std::ostream& out, const Snapshot& s, const std::string& layout,
            const std::string& variant, const std::string& method, int finish) {
    out << s.run << ',' << layout << ',' << variant << ',' << method << ',' << finish
        << ',' << s.calls << ',' << s.special << ',' << s.commands << ',' << s.waits
        << ',' << s.inheritances << ',' << s.backtracks << '\n';
}

// Same 7-column bays as the PIBT experiment, without the joint recovery layer.
Run bay(int row, Snapshot* snapshot) {
    DropletPositions positions{{1,{2,row}},{2,{4,row}}};
    if (row==3) positions.emplace(3,Point{4,1});
    Router router(7,row+1,positions,2,CostFieldMode::WaitForLatest,1,
                  PairRecoveryMode::OnRepetition,RoutingMode::ProtocolPibt);
    std::vector<VirtualModule> walls;
    for (int y=0;y<row;++y) {
        for (int x=0;x<7;++x) {
            const bool open = row==2 ? x==4 : (y==1 && x>=4) || (y==2 && x==4);
            if (!open) walls.push_back({1+x+7*y,{x,y},1});
        }
    }
    router.setBlockages(walls);
    router.addTasks({{1,1,{6,row},0},{2,2,{0,row},0}});
    Run run;
    auto previous=positions;
    for (int step=1;step<=50 && router.hasTasks();++step) {
        const auto before=positions;
        StepReport pulse;
        pulse.moves=router.planStep();
        if (snapshot) snapshot->capture(router,step);
        for (const auto& m:pulse.moves) pulse.observed.push_back({m.droplet,m.to});
        auditMoves(before,previous,pulse,7);
        router.applyFeedback(pulse.observed);
        run.pulses.push_back({pulse.moves,positions,{},{}});
        previous=before;
        if (!router.hasTasks()) run.finish=step;
    }
    return run;
}

void match(const Run& base, const Run& observed) {
    require(base.pulses.size()==observed.pulses.size(),"recording changed duration");
    checkPrefix(base,observed,static_cast<int>(base.pulses.size()));
}

void run(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    std::ofstream runs(folder/"runs.csv"), states(folder/"states.csv"), inputs(folder/"inputs.csv");
    runs << "run,layout,variant,method,finish,calls,special,commands,waits,inheritances,backtracks\n";
    states << "run,step,id,x,y,old_x,old_y,next_x,next_y,gx,gy,wait,cost,right,down,left,up\n";
    inputs << "layout,variant,n,outcomes,ports\n";
    int serial=0;
    for (int row:{2,3}) {
        Snapshot s{states,++serial};
        const auto base=bay(row,nullptr);
        const auto observed=bay(row,&s);
        match(base,observed);
        require(base.finish==observed.finish,"bay result changed");
        report(runs,s,row==2?"two_bay":"three_fixed","normal","basic",observed.finish);
    }
    delay_pilot::timelineEnabled=true;
    constexpr YieldArm basic{"basic",RoutingMode::ProtocolPibt};
    for (int n:{9,12,15,25}) {
        for (const auto& in:priority_trials::unseen(n)) {
            inputs << in.name << ',' << in.variant << ',' << in.count << ',' << in.outcomes << ',';
            for (const auto& [name,p]:in.ports)
                inputs << (name==in.ports.begin()->first?"":" ") << name << '=' << blockage::cell(p);
            inputs << '\n';
            for (const auto& arm:{basic,independent}) {
                Files none;
                Snapshot s{states,++serial};
                const auto base=measure(in,arm,{},none);
                const auto observed=measure(in,arm,{},none,nullptr,nullptr,nullptr,nullptr,&s);
                match(base.history,observed.history);
                require(base.log.finish==observed.log.finish,"recording changed completion");
                report(runs,s,in.name,in.variant,arm.name,observed.log.finish);
            }
        }
        std::cout << "Matched both methods, groups=" << n << std::endl;
    }
    delay_pilot::timelineEnabled=false;
    runs.flush();
    states.flush();
    inputs.flush();
    require(serial==130 && runs.good() && states.good() && inputs.good(),"incomplete observation");
}
} // namespace dependency_trials
