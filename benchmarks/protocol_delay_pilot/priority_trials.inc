namespace priority_trials {
using namespace impact_trials;

std::vector<Input> archived() {
    std::map<std::string,std::map<std::string,Point>> swaps;
    for (const auto& c : loadOrderedCases("survey/swap/inputs.csv",{20,30,50,69,75,112,118}))
        swaps["swap"+std::to_string(c.id)]=c.input.ports;
    std::ifstream file("impact_results/runs.csv");
    std::string line;
    require(bool(std::getline(file,line)),"missing archived runs");
    std::vector<Input> cases;
    while (std::getline(file,line)) {
        std::istringstream row(line);
        std::array<std::string,14> fields;
        for (auto& field:fields) require(bool(std::getline(row,field,',')),"invalid run");
        if (fields[3]!="ordered" || fields[9]!="0") continue;
        const int n=std::stoi(fields[4]);
        const int side=n<=12?30:60;
        Input in{fields[1],fields[2],n,side,side==30?4:9,std::stoi(fields[5]),n==12,{},fields[6]};
        if (in.review) in.ports=flow::inletPositions({30,2,1,4});
        else if (swaps.count(in.name)) in.ports=swaps.at(in.name);
        else in.ports=paper::sourcePorts(paper::caseForGroups(n).value());
        cases.push_back(in);
    }
    require(cases.size()==18,"archive count");
    return cases;
}

std::vector<Input> unseen(int n, int firstLayout=0) {
    const int side=n<=12 ? 30 : 60;
    const int edge=side-1;
    std::vector<Input> cases;
    for (int index=firstLayout; index<firstLayout+8; ++index) {
        const auto name="new"+std::to_string(n)+"_"+std::to_string(index);
        Input in{name,"",n,side,side==30?4:9,0,n==12,{},{}};
        std::mt19937 random(803000+n*100+index);
        std::array<std::vector<int>,4> slots;
        for (auto& edgeSlots : slots) {
            for (int start=3; start+2<=edge-2; start+=4) edgeSlots.push_back(start);
            std::shuffle(edgeSlots.begin(),edgeSlots.end(),random);
        }
        auto source=[&](int i, char leg) {
            if (!in.review) return paper::sourceName(i,leg);
            return flow::siteName(leg=='a'?"dispense_a":"dispense_b",i);
        };
        for (int i=0; i<n; ++i) {
            const int first=slots[i%4].at(i/4);
            for (char leg : {'a','b'}) {
                const int v=first+(leg=='b'?2:0);
                const Point border[]={{0,v},{edge,v},{v,0},{v,edge}};
                in.ports.emplace(source(i,leg),border[i%4]);
            }
        }
        if (index%2) {
            const int a=random()%n, b=(a+1+random()%(n-1))%n;
            std::swap(in.ports.at(source(a,'b')),in.ports.at(source(b,'b')));
        }
        std::set<std::string> seen;
        for (int draw=0; draw<2; ++draw) {
            std::mt19937 branch(924000+n*100+index*2+draw);
            std::bernoulli_distribution normal(in.review?0.9:0.7);
            in.variant="draw"+std::to_string(draw);
            in.outcomes.clear();
            for (int i=0; i<n; ++i)
                in.outcomes+=normal(branch)?(in.review?'P':'O'):(in.review?'F':'W');
            if (seen.insert(in.outcomes).second) cases.push_back(in);
        }
    }
    return cases;
}

void verifyEstimator() {
    using namespace priority_check;
    std::map<int,Group> groups;
    groups[1].remaining={{1,2},{2,9}};
    require(marginal(groups,1,1,false)==0,"partner has seven steps of slack");
    require(marginal(groups,1,2,false)==5,"only critical input loses five steps");
    groups[2].remaining={{3,12}};
    groups[2].tail={0,10,0.30};
    require(marginal(groups,1,2,true)==2,"three steps absorbed by another group");
    require(std::abs(marginal(groups,1,2,false)-1.4)<1e-10,"uncertain competitor");
    groups[1].tail={0,20,0.10};
    require(std::abs(marginal(groups,1,2,false)-1.76)<1e-10,"two independent branches");
}

void run(const std::filesystem::path& dir, int n) {
    verifyEstimator();
    require(n==0 || n==9 || n==12 || n==15 || n==25,"unknown size");
    std::filesystem::create_directories(dir);
    std::ofstream trials(dir/"inputs.csv"), scores(dir/"scores.csv"), labels(dir/"labels.csv");
    trials << "layout,variant,n,outcomes,finish,ports\n";
    scores << "layout,variant,drop,step,stage,A,B,C,D,fixed\n" << std::setprecision(14);
    labels << "layout,variant,drop,pause,finish,withheld\n";
    delay_pilot::timelineEnabled=true;
    Files noTrace;
    for (const auto& in : (n?unseen(n):archived())) {
        priority_check::Recorder recorder;
        auto base=measure(in,ordered,{},noTrace,nullptr,&recorder);
        const auto prefix=in.name+","+in.variant+",";
        trials << prefix << in.count << ',' << in.outcomes << ',' << base.log.finish << ',';
        const char* separator="";
        for (const auto& [name,p] : in.ports) {
            trials << separator << name << '=' << p.x << '/' << p.y;
            separator=" ";
        }
        trials << '\n';
        if (base.log.finish>0) {
            for (const auto& [d,t] : base.log.routes) {
                if (!t.firstMove) continue;
                const auto& s=recorder.initial.at(d);
                require(s.step==t.firstMove && s.distance>0,"snapshot misaligned");
                scores << prefix << d << ',' << s.step << ',' << t.operation << ',' << s.distance << ','
                       << s.waited << ',' << s.dag << ',' << s.risk << ',' << s.fixed << '\n';
            }
            scores.flush();
            if (n) for (const auto& [d,t] : base.log.routes) {
                if (!t.firstMove) continue;
                for (int k : {1,5,10}) {
                    auto trial=measure(in,ordered,{d,t.firstMove,k},noTrace,&base);
                    labels << prefix << d << ',' << k << ',' << trial.log.finish << ','
                           << trial.log.withheld << '\n';
                }
            }
        }
        trials.flush(); labels.flush();
        require(trials.good() && scores.good() && labels.good(),"priority output failed");
        std::cout << in.name << ' ' << in.variant << " finish " << base.log.finish << std::endl;
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace priority_trials
