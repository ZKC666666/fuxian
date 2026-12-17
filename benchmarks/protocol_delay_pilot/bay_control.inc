void bayControl(const std::filesystem::path& folder) {
    std::ofstream log(folder/"bay.csv");
    log << "method,step,ax,ay,bx,by,requests,expansions,event,complete\n";
    const Point aGoal{6,2}, bGoal{0,2};
    for (const auto& [mode, name] : std::vector<std::pair<RoutingMode, std::string>>{
            {RoutingMode::CostField,"cost"}, {RoutingMode::ProtocolPibt,"basic"},
            {RoutingMode::ProtocolSolo,"solo"}, {RoutingMode::ProtocolCross,"cross"}}) {
        DropletPositions positions{{1,{2,2}}, {2,{4,2}}}, previous = positions;
        Router router(7,3,positions,2,CostFieldMode::WaitForLatest,1,PairRecoveryMode::OnRepetition,mode);
        std::vector<VirtualModule> blocked;
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 7; ++x)
                if (x != 4) blocked.push_back({1+x+7*y,{x,y},1});
        router.setBlockages(blocked);
        router.addTasks({{1,1,aGoal,0},{2,2,bGoal,0}});
        int requests = 0;
        for (int step = 1; step <= 50 && router.hasTasks(); ++step) {
            const auto before = positions;
            StepReport pulse;
            pulse.moves = router.planStep();
            for (const auto& move : pulse.moves) {
                require(move.to.y < 3 && (move.to.y == 2 || move.to.x == 4), "bay wall");
                pulse.observed.push_back({move.droplet, move.to});
            }
            auditMoves(before, previous, pulse, 7);
            router.applyFeedback(pulse.observed);
            previous = before;
            const auto& stats = router.crossStepLast();
            requests += stats.pair_requests;
            log << name << ',' << step << ',' << positions.at(1).x << ',' << positions.at(1).y
                << ',' << positions.at(2).x << ',' << positions.at(2).y << ',' << stats.pair_requests
                << ',' << stats.expansions << ',' << stats.event << ',' << !router.hasTasks() << '\n';
        }
        if (mode == RoutingMode::ProtocolCross)
            require(requests > 0 && positions.at(1) == aGoal && positions.at(2) == bGoal,
                    "cross-step bay control failed");
    }
    log.flush();
    require(log.good(), "bay output failed");
}
