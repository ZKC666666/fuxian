namespace adaptive_trials {
using preview_audit::Case;
using preview_audit::Path;
using onset_trials::Attempt;

std::vector<Case> inputs(int first) {
    std::vector<Case> batch;
    for (auto c:swap_inputs::batch("unseen26",first-34000)) {
        auto& in=c.input;
        if (in.variant!="draw0") continue;
        int layout=std::stoi(in.name.substr(in.name.find('_')+1));
        require(in.side==30 && !in.review && in.handoff==0,"expected dense parallel protocol");
        std::mt19937 rng(929000000+in.count*100000+layout);
        for (int d=0;d<16;++d) {
            in.variant="draw"+std::to_string(d);
            for (auto& v:in.outcomes) v=rng()<3006477107u?'O':'W';
            batch.push_back(c);
        }
    }
    require(batch.size()==1024,"adaptive cases missing");
    return batch;
}

void checkRules() {
    Wait w;
    for(int i=1;i<=4;++i) {
        w.record(i,1,2,true);
        require(w.action('E',i+1,1)==(i==2?'S':i==4?'J':0),"timing");
        require(!w.action('E',i+2,1) && !w.action('E',i+1,2),"stale trigger");
    }
    w.record(6,1,2,true);
    w.record(7,1,3,false);
    require(!w.action('E',8,1) && w.action('D',8,1)=='S',"orientation");
    w.record(8,1,3,true);
    w.record(9,1,3,true);
    require(!w.action('E',10,1) && w.action('D',10,1)=='J',"peer changed");
    w.record(10,2,0,false);
    require(w.age==1 && !w.same,"task reset");
}

struct Delays {
    int waits=0,ge10=0,ge20=0,ge30=0,moves=0,peak=0;
    explicit Delays(const onset_trials::Trial& t) {
        std::array<int,65> duration{},last{};
        int tick=0;
        for(const auto& p:t.result.history.pulses) {
            ++tick;
            for(const auto& m:p.moves) {
                int& age=duration.at(m.droplet);
                if(last[m.droplet]!=tick-1) age=0;
                last[m.droplet]=tick;
                if(m.from==m.to) {
                    ++age;
                    ++waits;
                    peak=std::max(peak,age);
                    ge10+=age==10;
                    ge20+=age==20;
                    ge30+=age==30;
                } else {
                    age=0;
                    ++moves;
                }
            }
        }
        require(tick==int(t.clock.cycles.size()),"history length");
    }
};

void runCase(const Case& c,int index,std::ostream& runs,std::ostream& timing,std::ostream& stalls) {
    std::vector<int> wave;
    for(int j=0;j<5;++j) {
        const char arm=char('A'+(j+index)%5);
        Policy policy{arm};
        std::vector<long long> routing;
        routing.reserve(500);
        const onset_trials::Trial t(c,'B',{},{},nullptr,{},policy.hook(),&routing);
        if(!j) wave=t.modules;
        require(t.modules==wave,"different initial assignment");
        const int finish=std::max(0,t.result.log.finish);
        if(!finish) preview_audit::trace(c,arm,t.result,stalls);
        require(t.clock.cycles.size()==size_t(finish?finish:500) && !routing.empty(),"missing timing");
        Delays d(t);
        const auto prefix=c.prefix(arm);
        runs<<prefix<<finish<<','<<d.moves<<','<<d.waits<<','<<d.ge10<<','<<d.ge20<<','<<d.ge30<<','<<d.peak;
        for(auto s:{policy.single,policy.pair})
            runs<<','<<s.tries<<','<<s.started<<','<<s.steps<<','<<s.changed;
        runs<<'\n';
        timing<<prefix;
        site_preview::series(timing,routing);
        timing<<',';
        site_preview::series(timing,t.clock.cycles);
        timing<<'\n';
    }
}

void evaluate(const Path& root,bool smoke) {
    checkRules();
    auto batch=inputs(41000);
    wave_trials::checkInputs(root,batch);
    delay_pilot::timelineEnabled=true;
    std::ostringstream discard;
    runCase(batch[0],0,discard,discard,discard);
    const auto dir=smoke?root/"smoke":root;
    std::filesystem::create_directories(dir);
    std::ofstream runs(dir/"runs.csv"),timing(dir/"timing.csv"),stalls(dir/"stalls.csv");
    stalls<<"layout,variant,level,arm,tick,moves,positions,starts,completions\n";
    runs<<"layout,variant,level,arm,finish,moves,waits,ge10,ge20,ge30,peak,"
          "S_tries,S_started,S_steps,S_changed,J_tries,J_started,J_steps,J_changed\n";
    timing<<"layout,variant,level,arm,routing,cycles\n";
    for(int i=0;i<int(batch.size());++i) {
        if(smoke && i%64!=0) continue;
        runCase(batch[i],i,runs,timing,stalls);
        if(i%128==127) std::cout<<i+1<<" cases"<<std::endl;
    }
    runs.flush();
    timing.flush();
    stalls.flush();
    require(runs.good() && timing.good() && stalls.good(),"missing run output");
    delay_pilot::timelineEnabled=false;
}

// Separate replay for inspection only. Never mix its clock with the formal benchmark.
void inspect(const Path& root) {
    auto batch=inputs(41000);
    wave_trials::checkInputs(root,batch);
    delay_pilot::timelineEnabled=true;
    std::ofstream trace(root/"inspect.csv"),summary(root/"replay.csv");
    trace<<"layout,variant,level,arm,tick,id,age,opposed,same,planned_wait,busy,eligible,chosen,started,actual_wait\n";
    summary<<"layout,variant,level,arm,finish,moves,waits,ge10,ge20,ge30,peak,S_tries,J_tries\n";
    for(const auto& c:batch) {
        if(c.level!="random") continue;
        if(c.input.name!="new16_41005" && !(c.input.name=="new16_41001" &&
            (c.input.variant=="draw8" || c.input.variant=="draw11"))) continue;
        for(char arm:std::string("CE")) {
            Policy policy{arm};
            cycle_probe::Hook observer=[&](const Router& r,const Agents& agents,PibtAssignment& assigned) {
                const int tick=site_probe::timer->tick;
                const auto before=assigned.destinations;
                const auto history=policy.waits;
                const bool busy=policy.active && policy.last+1==tick;
                const auto singles=policy.single, pairs=policy.pair;
                policy.act(tick,r,agents,assigned);
                const bool tried=policy.single.tries>singles.tries || policy.pair.tries>pairs.tries;
                const bool began=policy.single.started>singles.started || policy.pair.started>pairs.started;
                for(size_t i=0;i<agents.size();++i) {
                    const auto& a=agents[i];
                    const auto& w=history.at(a.droplet);
                    if(w.tick+1!=tick || (w.age!=2 && w.age!=4)) continue;
                    const auto action=w.action(arm,tick,StallObserver::liveTasks(r).at(a.droplet).operation);
                    const bool chosen=tried && policy.lastRequest==a.droplet;
                    trace<<c.prefix(arm)<<tick<<','<<a.droplet<<','<<w.age<<','<<w.opposed<<','<<w.same<<','
                         <<(a.current==before[i])<<','<<busy<<','<<(action?action:'-')<<','<<chosen<<','
                         <<(chosen && began)<<','<<(a.current==assigned.destinations[i])<<'\n';
                }
            };
            const onset_trials::Trial t(c,'B',{},{},nullptr,{},observer);
            Delays d(t);
            summary<<c.prefix(arm)<<std::max(0,t.result.log.finish)<<','<<d.moves<<','<<d.waits<<','
                   <<d.ge10<<','<<d.ge20<<','<<d.ge30<<','<<d.peak<<','<<policy.single.tries<<','<<policy.pair.tries<<'\n';
        }
    }
    require(trace.good() && summary.good(),"inspection output");
    delay_pilot::timelineEnabled=false;
}

void run(const Path& root,const std::string& command) {
    if(command=="inspect") return inspect(root);
    if(command=="smoke" || command=="run") return evaluate(root,command=="smoke");
    if(command.find("freeze")==0) {
        const int first=std::stoi(command.substr(6));
        std::filesystem::create_directories(root);
        std::ofstream out(root/"inputs.csv");
        out<<detour_trials::manifest(inputs(first));
        require(out.good(),"manifest write failed");
        return;
    }
    throw std::invalid_argument("unknown adaptive command");
}
}
