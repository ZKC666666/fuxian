#include "bay_control.inc"

struct ProtocolTrial {
    int groups, pct, seed;
    const Site* fault;
};

void runProtocolTrial(const ProtocolTrial& trial, int method, int rep,
                      std::ostream& out, std::ostream& trace, std::ostream& diagnostic,
                      std::ostream* events = nullptr) {
    constexpr RoutingMode modes[]{RoutingMode::CostField, RoutingMode::Pibt,
                                  RoutingMode::ProtocolPibt, RoutingMode::ProtocolPibt,
                                  RoutingMode::ProtocolSolo, RoutingMode::ProtocolCross,
                                  RoutingMode::ProtocolSolo, RoutingMode::ProtocolCross,
                                  RoutingMode::ProtocolPibt, RoutingMode::ProtocolSolo, RoutingMode::ProtocolCross};
    constexpr const char* names[]{"cost", "legacy", "basic", "handoff", "solo", "cross",
                                  "handoff_solo", "handoff_cross", "late_basic", "late_solo", "late_cross"};
    const auto cfg = paper::caseForGroups(trial.groups).value();
    const auto branches = paper::outcomesFor(cfg, trial.pct, trial.seed);
    const auto* fault = trial.fault;
    const std::string prefix = std::to_string(trial.groups) + "," + std::to_string(trial.pct) + "," +
        std::to_string(trial.seed) + "," + std::to_string(fault ? fault->move.droplet : 0) + "," + names[method];
    delay_pilot::ProtocolAudit audit{modes[method], prefix, rep < 0 ? &trace : nullptr};
    const bool handoff = method == 3 || method >= 6;
    if (handoff) audit.prefixEnd = method >= 8 ? 132 : fault->step;
    if (rep < 0) audit.events = events;
    if (rep < 0 && fault) audit.diagnostic = &diagnostic;
    std::optional<Run> reference;
    if (fault) {
        delay_pilot::ProtocolAudit control{handoff ? RoutingMode::CostField : modes[method], prefix, nullptr};
        reference = simulate(cfg, branches, nullptr, nullptr, false, fault->step, nullptr, nullptr, &control);
        const auto& moves = reference->pulses.at(fault->step - 1).moves;
        if (std::none_of(moves.begin(), moves.end(), [&](const auto& m){return sameMove(m, fault->move);})) {
            out << prefix << ',' << rep << ",unmatched" << std::string(events ? 33 : 23, ',') << '\n';
            return;
        }
    }
    const auto r = simulate(cfg, branches, fault ? &*reference : nullptr, fault, false,
                            fault ? 2000 : 500, nullptr, nullptr, &audit);
    const auto& timing = r.routing;
    if (method) require(timing.decisions == audit.pibt.decisions + audit.reserved + audit.shared + audit.special + audit.prefixCalls,
                        "routing source count mismatch");
    require(audit.tasks.size() + audit.arrivals <= static_cast<std::size_t>(4*trial.groups), "route overflow");
    out << prefix << ',' << rep << ',' << (r.finish > 0 ? "done" : "timeout") << ',' << r.finish
        << ',' << audit.arrivals << ',' << audit.tasks.size() << ',' << audit.lastArrival
        << ',' << r.last_protocol_event << ',' << audit.lastMove << ',' << audit.moved
        << ',' << timing.decisions << ',' << timing.total << ',' << timing.peak << ',' << timing.over
        << ',' << audit.pibt.decisions << ',' << audit.pibt.total << ',' << audit.pibt.over
        << ',' << audit.pibtThroughLastMove << ',' << audit.reserved << ',' << audit.shared
        << ',' << audit.special << ',' << audit.inheritance << ',' << audit.backtracks
        << ',' << r.injected << ',' << audit.prefixCalls << ',' << r.unfinished_routes;
    if (events)
        out << ',' << audit.soloSearches << ',' << audit.requests << ',' << audit.found << ','
            << audit.expansions << ',' << audit.holds << ',' << audit.recovery.decisions << ','
            << audit.recovery.total << ',' << audit.recovery.over << ',' << value(r.arrival,3)
            << ',' << value(r.arrival,4);
    out << '\n';
}

void compareProtocol(const std::filesystem::path& folder, int repeats, bool compare = false) {
    if (repeats < 1) throw std::invalid_argument("positive repetition count required");
    std::filesystem::create_directories(folder);
    std::ofstream out(folder/"runs.csv"), trace(folder/"moves.csv");
    std::ofstream diagnostic(folder/"candidates.csv");
    diagnostic << "groups,pct,seed,fault,method,step,drops,a,b,old_a,old_b,active,reserved,goal,chosen,candidate,rejection,cost\n";
    out << "groups,pct,seed,fault,method,rep,status,finish,arrivals,pending,last_arrival,last_event,"
           "last_move,moved,decisions,ns,peak_ns,over250,pibt,pibt_ns,pibt_over250,pibt_until_last_move,"
           "reserved,shared,special,inheritances,backtracks,injected,prefix_calls,remaining";
    std::ofstream events;
    if (compare) {
        bayControl(folder);
        events.open(folder/"events.csv");
        events << "groups,pct,seed,fault,method,step,solo_searches,pair_requests,expansions,event\n";
        out << ",solo_searches,pair_requests,found,expansions,holds,recovery_calls,recovery_ns,recovery_over,arrival3,arrival4";
    }
    out << '\n';
    trace << "groups,pct,seed,fault,method,step,source,id,x,y,plan_x,plan_y,actual_x,actual_y,goal_x,goal_y,module\n";
    const Site fault46{8,{46,{52,2},{52,1}}}, fault3{9,{3,{55,3},{54,3}}};
    std::vector<ProtocolTrial> trials;
    for (int n : {9, 15, 25})
        for (const auto [pct, seed] : {std::pair{100,1400}, {90,1500}, {70,1600}, {50,1700}})
            trials.push_back({n, pct, seed, nullptr});
    trials.push_back({25,70,1600,&fault46});
    trials.push_back({25,70,1600,&fault3});
    for (const auto& trial : trials) {
        std::vector<int> methods = compare ? std::vector<int>{0,2,4,5} : std::vector<int>{0,1,2};
        if (trial.fault) {
            methods.push_back(3);
            if (compare) methods.insert(methods.end(), {6,7,8,9,10});
        }
        const int count = static_cast<int>(methods.size());
        for (int rep = -1; rep < repeats; ++rep)
            for (int offset = 0; offset < count; ++offset)
                runProtocolTrial(trial, methods[(rep + count + offset) % count], rep, out, trace,
                                 diagnostic, compare ? &events : nullptr);
        out.flush();
        trace.flush();
        diagnostic.flush();
        if (compare) {
            events.flush();
            require(events.good(), "event output failed");
        }
        require(out.good() && trace.good() && diagnostic.good(), "protocol output failed");
        std::cout << trial.groups << " groups, " << trial.pct << "%, fault "
                  << (trial.fault ? trial.fault->move.droplet : 0) << std::endl;
    }
}
