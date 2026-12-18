namespace blockage_trials {
using namespace impact_trials;

// A final-step signature is a screening result, not a cause assigned to other cases.
void screen(const std::filesystem::path& dir) {
    std::ofstream out(dir/"screen.csv");
    out << "layout,variant,method,finish,last_decision,leader,waiter,pair_steps,blocked_steps\n";
    for (int n:{9,12,15,25}) for (const auto& in:priority_trials::unseen(n)) {
        for (auto mode:{conflict::Mode::Baseline,conflict::Mode::Risk}) {
            conflict::Trial trial{mode};
            blockage::Probe probe{};
            Files none;
            const auto result=measure(in,ordered,{},none,nullptr,nullptr,&trial,&probe);
            out << in.name << ',' << in.variant << ',' << (mode==conflict::Mode::Risk?"D":"original")
                << ',' << result.log.finish << ',' << probe.last << ',' << probe.previousPair[0]
                << ',' << probe.previousPair[1] << ',' << probe.samePair << ',' << probe.blockedSteps << '\n';
        }
    }
    out.flush();
    require(out.good(),"screen write failed");
}

void run(const std::filesystem::path& dir) {
    std::filesystem::create_directories(dir);
    std::ofstream trace(dir/"state.csv"), options(dir/"options.csv"), maps(dir/"maps.csv"),
                  runs(dir/"runs.csv"), moves(dir/"moves.csv");
    trace << "variant,arm,step,id,pos,goal,leader,waiter,pibt,still,searches,tasks,goal_now,goal_old\n";
    options << "variant,arm,step,id,cell,cost,region,now,old\n";
    maps << "variant,arm,step,id,cell,region,now,old\n";
    runs << "variant,arm,finish,arrive22,arrive27\n";
    moves << "variant,arm,step,id,from,to\n";
    delay_pilot::timelineEnabled=true;
    blockage::Snapshots output{trace,options,maps};
    struct Arm {std::string name; int swaps; YieldOrder order; int restore=13;};
    const Arm arms[]={{"third",3,YieldOrder::LowerFirst},{"two",2,YieldOrder::LowerFirst},
                      {"higher",3,YieldOrder::HigherFirst},{"free",3,YieldOrder::Independent},
                      {"independent",3,YieldOrder::Independent,501}};
    int count=0;
    for (const auto& in:priority_trials::unseen(15)) {
        if (in.name!="new15_2") continue;
        ++count;
        Run reference;
        for (auto arm:arms) {
            const auto label=in.variant+","+arm.name;
            conflict::Trial trial{conflict::Mode::RiskPrefix};
            trial.swapLimit=arm.swaps;
            blockage::Probe probe{label,&output,arm.order,12,arm.restore};
            Files none;
            auto result=measure(in,ordered,{},none,nullptr,nullptr,&trial,&probe);
            require(trial.swaps==arm.swaps,"incomplete prefix");
            if (arm.name=="third") reference=result.history;
            else checkPrefix(reference,result.history,arm.swaps==2?10:11);
            runs << label << ',' << result.log.finish << ',' << result.log.routes.at(22).arrival
                 << ',' << result.log.routes.at(27).arrival << '\n';
            int step=0;
            for (const auto& pulse:result.history.pulses) {
                ++step;
                for (const auto& m:pulse.moves)
                    if (m.droplet==22 || m.droplet==27)
                        moves << label << ',' << step << ',' << m.droplet << ','
                              << blockage::cell(m.from) << ',' << blockage::cell(m.to) << '\n';
            }
        }
    }
    require(count==2,"expected two draws");
    screen(dir);
    for (auto f:{&trace,&options,&maps,&runs,&moves}) {
        f->flush();
        require(f->good(),"diagnostic write failed");
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace blockage_trials
