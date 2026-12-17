void compareSearch(const std::filesystem::path& folder, int repeats) {
    using delay_pilot::Method;
    if (repeats < 1) throw std::invalid_argument("positive repetition count required");
    std::filesystem::create_directories(folder);
    std::ofstream runs(folder / "runs.csv"), ticks(folder / "ticks.csv");
    runs << "fault,step,policy,method,repeat,first_search,attempts,expanded,stored,limit_hits,truncated,"
            "waits,length,arrival3,arrival4,mix,finish,decisions,total_ns,peak_ns,over250,"
            "search_calls,search_ns,search_peak_ns,search_over250\n";
    ticks << "fault,policy,method,repeat,tick,ns,searched,expanded,stored,waits,length,"
             "a,b,old_a,old_b,next_a,next_b\n";
    const auto cfg = paper::caseForGroups(25).value();
    const auto branches = paper::outcomesFor(cfg, 70, 1600);
    const auto base = simulate(cfg, branches);
    require(base.finish == 129, "no-fault protocol changed");
    delay_pilot::allowOwners = true;
    constexpr Method methods[] = {Method::Bfs, Method::Astar, Method::Sliced};
    constexpr const char* names[] = {"bfs", "astar", "sliced"};
    for (const auto [id, at] : {std::pair{46, 8}, std::pair{3, 9}}) {
        const auto& moves = base.travel.at(id);
        const auto fault = std::find_if(moves.begin(), moves.end(), [at](const Site& s){ return s.step == at; });
        require(fault != moves.end(), "missing fault site");
        for (bool retry : {false, true}) {
            const auto policy = retry ? "retry" : "replan";
            for (int rep = 0; rep < repeats; ++rep) {
                for (int offset = 0; offset < 3; ++offset) {
                    const int method = (rep + offset) % 3;
                    delay_pilot::Probe probe{methods[method], {}, {}};
                    delay_pilot::probe = &probe;
                    const auto r = simulate(cfg, branches, &base, &*fault, retry, 2000);
                    delay_pilot::probe = nullptr;
                    const auto& s = probe.stats;
                    require(r.first_search == 133 && !r.recovery.empty(), "unexpected search origin");
                    runs << id << ',' << at << ',' << policy << ',' << names[method] << ',' << rep
                         << ',' << r.first_search << ',' << s.attempts << ',' << s.expanded << ',' << s.stored
                         << ',' << r.limit_hits << ',' << (s.truncated || r.limit_hits > 0)
                         << ',' << s.waits << ',' << s.length
                         << ',' << value(r.arrival, 3) << ',' << value(r.arrival, 4)
                         << ',' << value(r.start, 3) << ',' << r.finish;
                    for (const auto& t : {r.routing, r.search})
                        runs << ',' << t.decisions << ',' << t.total << ',' << t.peak << ',' << t.over;
                    runs << '\n';
                    for (const auto& t : r.recovery) {
                        ticks << id << ',' << policy << ',' << names[method] << ',' << rep << ',' << t.step
                              << ',' << t.ns << ',' << t.searched << ',' << t.stats.expanded << ','
                              << t.stats.stored << ',' << t.stats.waits << ',' << t.stats.length;
                        for (auto p : {t.a, t.b, t.old_a, t.old_b, t.next_a, t.next_b})
                            ticks << ',' << delay_pilot::xy(p);
                        ticks << '\n';
                    }
                    if (!rep) std::cout << id << ' ' << policy << ' ' << names[method] << " visits "
                        << s.expanded << " stored " << s.stored << " waits " << s.waits
                        << " length " << s.length << " mix " << value(r.start, 3) << " finish "
                        << r.finish << " hits " << r.limit_hits << '\n';
                }
            }
        }
    }
    runs.flush();
    ticks.flush();
    require(runs.good() && ticks.good(), "search result output failed");
}
