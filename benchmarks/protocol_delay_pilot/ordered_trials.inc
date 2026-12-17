// Reuse the archived branch outcomes and exact port assignments, including the swap.
struct OrderedCase {
    int id;
    paper::ParallelCase cfg;
    std::vector<std::string> branches;
    delay_pilot::SurveyInput input;
};

std::vector<OrderedCase> loadOrderedCases(const std::filesystem::path& path,
                                           std::set<int> wanted = {50,69,75,112,118}) {
    std::ifstream file(path);
    std::string line;
    require(bool(std::getline(file,line)), "cannot open survey/swap/inputs.csv");
    std::vector<OrderedCase> cases;
    while (std::getline(file,line)) {
        std::istringstream row(line);
        std::array<std::string,10> fields;
        for (auto& field : fields) require(bool(std::getline(row,field,',')), "incomplete input row");
        int id = std::stoi(fields[0]);
        if (!wanted.erase(id)) continue;
        const auto cfg = paper::caseForGroups(std::stoi(fields[2])).value();
        require(fields[1]=="swap" && std::stoi(fields[3])==cfg.chip_side &&
                fields[6].size()==static_cast<size_t>(cfg.groups), "invalid swap case");
        OrderedCase c{id,cfg,{},{}};
        std::istringstream ports(fields[7]);
        for (int i=0; i<cfg.groups; ++i) {
            require(fields[6][i]=='O' || fields[6][i]=='W',"invalid outcome");
            c.branches.push_back(fields[6][i]=='O' ? "output" : "waste");
            for (char side : {'a','b'}) {
                Point p{};
                char separator;
                require((ports >> p.x >> separator >> p.y) && separator=='/', "invalid source port");
                c.input.ports.emplace(paper::sourceName(i,side),p);
            }
        }
        cases.push_back(std::move(c));
    }
    require(wanted.empty(),"missing archived swap cases");
    return cases;
}

struct YieldArm {
    const char* name;
    RoutingMode mode;
    YieldOrder order = YieldOrder::Independent;
};

struct YieldOutput {
    std::ofstream runs, decisions, trace;
    explicit YieldOutput(const std::filesystem::path& dir)
        : runs(dir/"runs.csv"), decisions(dir/"decisions.csv"), trace(dir/"pairs.csv") {
        runs << "case_id,rep,method,switch_after,finish,last_event,decisions,total_ns,over250,"
                "solo_searches,cross_requests,expanded,holds,gate_fallbacks\n";
        decisions << "case_id,rep,method,step,ns,leader,waiter,searches,expanded\n";
        trace << "case_id,rep,method,step,id,x,y,next_x,next_y\n";
    }

    void measure(const OrderedCase& c, const Run& reference, const StallObserver& observer,
                 const YieldArm& arm, int rep) {
        auto input = c.input;
        input.switchAfter = observer.first;
        input.recovery = arm.mode;
        input.order = arm.order;
        std::vector<delay_pilot::DecisionSample> samples;
        samples.reserve(500);
        input.decisions = &samples;
        delay_pilot::ProtocolAudit audit{arm.mode,"",nullptr};
        const auto run = simulate(c.cfg,c.branches,nullptr,nullptr,false,500,nullptr,nullptr,&audit,&input);
        checkPrefix(reference,run,input.switchAfter);
        if (arm.mode==RoutingMode::ProtocolPibt) checkPrefix(reference,run,500);
        const auto prefix = std::to_string(c.id)+","+std::to_string(rep)+","+arm.name+",";
        int holds = 0;
        for (const auto& s : samples) {
            if (s.waiter) {
                ++holds;
                const auto& moves = run.pulses.at(s.step-1).moves;
                require(std::any_of(moves.begin(),moves.end(),[&](const auto& m){
                    return m.droplet==s.waiter && m.from==m.to;
                }), "waiting droplet moved");
            }
            if (rep) decisions << prefix << s.step << ',' << s.ns << ',' << s.leader << ','
                               << s.waiter << ',' << s.searches << ',' << s.expansions << '\n';
        }
        if (!rep) return;
        const auto& t = run.routing;
        runs << prefix << input.switchAfter << ',' << run.finish << ',' << run.last_protocol_event << ','
             << t.decisions << ',' << t.total << ',' << t.over << ',' << audit.soloSearches << ','
             << audit.requests << ',' << audit.expansions << ',' << holds << ',' << audit.special << '\n';
        if (rep==1) {
            // Select the pair for plotting only after the simulated run.
            for (const auto& e : observer.events) {
                if (e.threshold!=0 || e.label!="mutual") continue;
                int step=0;
                for (const auto& pulse : run.pulses) {
                    ++step;
                    for (const auto& m : pulse.moves)
                        if (m.droplet==e.id)
                            trace << prefix << step << ',' << e.id << ',' << m.from.x << ',' << m.from.y
                                  << ',' << m.to.x << ',' << m.to.y << '\n';
                }
            }
        }
    }
};

void compareYield(const std::filesystem::path& dir, int repeats) {
    require(repeats>0,"expected positive repeat count");
    const auto cases = loadOrderedCases("survey/swap/inputs.csv");
    std::filesystem::create_directories(dir);
    YieldOutput out(dir);
    const YieldArm arms[] = {{"basic",RoutingMode::ProtocolPibt}, {"solo",RoutingMode::ProtocolSolo},
        {"ordered",RoutingMode::ProtocolSolo,YieldOrder::LowerFirst}, {"cross",RoutingMode::ProtocolCross},
        {"reverse",RoutingMode::ProtocolSolo,YieldOrder::HigherFirst}};
    for (const auto& c : cases) {
        StallObserver observer;
        auto input = c.input;
        input.monitor = &observer;
        delay_pilot::ProtocolAudit audit{RoutingMode::ProtocolPibt,"",nullptr};
        const auto reference = simulate(c.cfg,c.branches,nullptr,nullptr,false,500,nullptr,nullptr,&audit,&input);
        require(reference.finish<0 && observer.first>0,"survey stall did not reproduce");
        for (int rep=0; rep<=repeats; ++rep) {
            for (int i=0; i<5; ++i) out.measure(c,reference,observer,arms[(rep+i)%5],rep);
        }
        out.runs.flush(); out.decisions.flush(); out.trace.flush();
        require(out.runs.good() && out.decisions.good() && out.trace.good(),"write failed");
        std::cout << "finished case " << c.id << " switch after " << observer.first << std::endl;
    }
}
