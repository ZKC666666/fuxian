struct SurveyFiles {
    std::ofstream cases, runs, samples;
    explicit SurveyFiles(const std::filesystem::path& folder)
        : cases(folder/"inputs.csv"), runs(folder/"runs.csv"), samples(folder/"events.csv") {
        cases << "case_id,layout,groups,side,pct,seed,branches,ports,commands,selected\n";
        runs << "case_id,trial,fault_step,drop,from_x,from_y,to_x,to_y,finish,last_event,pending,special,"
                "first,trigger,switch_after,solo_finish,solo_searches,cross_finish,cross_requests,cross_found,"
                "stable_from_200,late_solo,late_cross\n";
        samples << "case_id,trial,step,threshold,id,module,x,y,gx,gy,type,blockers,cycle,frozen_distance\n";
    }
    void flush() {
        cases.flush(); runs.flush(); samples.flush();
        require(cases.good() && runs.good() && samples.good(), "survey output failed");
    }
};

void checkPrefix(const Run& basic, const Run& treatment, int end) {
    for (int i=0; i<end; ++i) {
        const auto& a = basic.pulses.at(i);
        const auto& b = treatment.pulses.at(i);
        require(a.positions == b.positions && a.starts == b.starts && a.completions == b.completions &&
                std::equal(a.moves.begin(),a.moves.end(),b.moves.begin(),b.moves.end(),sameMove),
                "treatment diverged before handoff");
    }
}

struct SurveyCase {
    paper::ParallelCase cfg;
    std::vector<std::string> branches;
    delay_pilot::SurveyInput input;
    int number;
    SurveyFiles& files;

    Run measure(int trial, const Run* reference, const Site* fault) const {
        StallObserver observer;
        auto request = input;
        request.monitor = &observer;
        delay_pilot::ProtocolAudit audit{RoutingMode::ProtocolPibt,"",nullptr};
        auto base = simulate(cfg,branches,reference,fault,false,500,nullptr,nullptr,&audit,&request);
        std::string trigger;
        for (const auto& e : observer.events) {
            files.samples << number << ',' << trial << ',' << e.tick << ',' << e.threshold << ','
                << e.id << ',' << e.module << ',' << e.at.x << ',' << e.at.y << ','
                << e.goal.x << ',' << e.goal.y << ',' << e.label << ',' << e.blockers << ','
                << e.cycle << ',' << e.distance << '\n';
            if (e.threshold == 4 && e.tick == observer.first && (e.label=="solo" || e.label=="mutual")) {
                if (trigger.empty()) trigger = e.label;
                else if (trigger != e.label) trigger = "mixed";
            }
        }
        const int injected = fault ? fault->step : 0;
        const auto m = fault ? fault->move : MoveCommand{};
        auto& out = files.runs;
        out << number << ',' << trial << ',' << injected << ',' << m.droplet << ',' << m.from.x
            << ',' << m.from.y << ',' << m.to.x << ',' << m.to.y << ',' << base.finish << ','
            << base.last_protocol_event << ',' << audit.tasks.size() << ',' << observer.special << ','
            << observer.first << ',' << trigger;
        auto replay = [&](int after, bool counts) {
            request.monitor = nullptr;
            request.switchAfter = after;
            for (auto mode : {RoutingMode::ProtocolSolo,RoutingMode::ProtocolCross}) {
                request.recovery = mode;
                delay_pilot::ProtocolAudit arm{mode,"",nullptr};
                const auto result = simulate(cfg,branches,reference,fault,false,500,nullptr,nullptr,&arm,&request);
                checkPrefix(base,result,after);
                out << ',' << result.finish;
                if (!counts) continue;
                if (mode == RoutingMode::ProtocolSolo) out << ',' << arm.soloSearches;
                else out << ',' << arm.requests << ',' << arm.found;
            }
        };
        if (observer.first && observer.first >= injected && observer.first < 500) {
            out << ',' << observer.first;
            replay(observer.first,true);
        } else out << ",,,,,,";
        // Retrospective diagnostic only. Keep the entire prefix, including the fault.
        constexpr int late = 200;
        if (base.finish < 0 && injected <= late) {
            const auto& snapshot = base.pulses.at(late-1).positions;
            const bool stable = base.last_protocol_event <= late &&
                std::all_of(base.pulses.begin()+late,base.pulses.end(),
                            [&](const Pulse& p){return p.positions == snapshot;});
            out << ',' << stable;
            replay(late,false);
        } else out << ",,,";
        out << '\n';
        return base;
    }

    void run(const std::string& layout, int pct, unsigned seed, int sampleCount) const {
        const auto base = measure(0,nullptr,nullptr);
        std::vector<Site> sites;
        for (const auto& [id, moves] : base.travel)
            sites.insert(sites.end(),moves.begin(),moves.end());
        std::sort(sites.begin(),sites.end(),[](const auto& a,const auto& b){
            return std::tie(a.step,a.move.droplet) < std::tie(b.step,b.move.droplet);
        });
        const int count = base.finish < 0 ? 0 : std::min(sampleCount,static_cast<int>(sites.size()));
        require(count > 0 || base.finish < 0, "no actual movement");
        files.cases << number << ',' << layout << ',' << cfg.groups << ',' << cfg.chip_side << ','
                    << pct << ',' << seed << ',';
        for (const auto& s : branches) files.cases << (s=="output" ? 'O' : 'W');
        files.cases << ',';
        for (int i=0; i<cfg.groups; ++i)
            for (auto side : {'a','b'}) files.cases << delay_pilot::xy(input.ports.at(paper::sourceName(i,side))) << ' ';
        files.cases << ',' << sites.size() << ',' << count << '\n';
        std::mt19937 random(seed + cfg.groups*1000u + pct*10000u);
        for (int i=0; i<count; ++i) {
            const auto lo = sites.size()*i/count, hi = sites.size()*(i+1)/count;
            const auto index = std::uniform_int_distribution<std::size_t>(lo,hi-1)(random);
            measure(i+1,&base,&sites[index]);
        }
        files.flush();
    }
};

void surveyStalls(const std::filesystem::path& folder, const std::string& layout, int samples) {
    require(layout=="default" || layout=="compact" || layout=="swap" || layout=="shuffle" || layout=="exhaustive",
            "unknown layout");
    require(samples>0,"expected positive fault count");
    std::filesystem::create_directories(folder);
    SurveyFiles files(folder);
    int number = 0;
    for (int groups : {9,15,25}) {
        if ((layout=="compact" && groups==9) || (layout=="exhaustive" && groups!=25)) continue;
        auto cfg = paper::caseForGroups(groups).value();
        if (layout=="compact") {
            cfg.modules_per_side = groups==15 ? 4 : 7;
            cfg.chip_side = groups==15 ? 30 : 45;
        }
        std::set<std::string> seen;
        for (const auto [pct, initial] : {std::pair{100,1400}, {90,1500}, {70,1600}, {50,1700}}) {
            if (layout=="exhaustive" && pct!=70) continue;
            const int seeds = layout=="exhaustive" ? 1 : 12;
            for (int offset=0; offset<seeds; ++offset) {
                const unsigned seed = initial + offset;
                auto outcomes = paper::outcomesFor(cfg,pct,seed);
                delay_pilot::SurveyInput input{paper::sourcePorts(cfg)};
                if (layout=="shuffle" || layout=="swap") {
                    std::mt19937 rng(700000u + groups*10000u + seed);
                    std::vector<Point> b;
                    for (int i=0; i<groups; ++i) b.push_back(input.ports.at(paper::sourceName(i,'b')));
                    if (layout=="shuffle") std::shuffle(b.begin(),b.end(),rng);
                    else {
                        const auto a = rng()%groups;
                        const auto other = (a+1+rng()%(groups-1))%groups;
                        std::swap(b[a],b[other]);
                    }
                    for (int i=0; i<groups; ++i) input.ports.at(paper::sourceName(i,'b')) = b[i];
                }
                std::ostringstream signature;
                for (const auto& branch : outcomes) signature << branch << ' ';
                for (const auto& port : input.ports) signature << delay_pilot::xy(port.second) << ' ';
                if (!seen.insert(signature.str()).second) continue;
                SurveyCase experiment{cfg,outcomes,input,++number,files};
                experiment.run(layout,pct,seed,samples);
            }
            std::cout << layout << ' ' << groups << ' ' << pct << " cases " << number << std::endl;
        }
    }
}
