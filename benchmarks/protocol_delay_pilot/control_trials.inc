namespace control_trials {
using namespace impact_trials;
using task_priority::Mode;
using task_priority_trials::Policy;

struct Output {
    yield_survey::Output raw;
    std::ofstream stats,times,example;
    explicit Output(const std::filesystem::path& dir):
        raw(dir,false),stats(dir/"actions.csv"),times(dir/"times.csv"),example(dir/"example.csv") {
        stats<<"run,ranking,starts,swaps,planned,changed,completed,aborted\n";
        times<<"run,round,ns\n";
        example<<"run,step,id,from,to,rank\n";
    }
    void check() {
        raw.check();
        for(auto* f:{&stats,&times,&example}) {
            f->flush();
            require(f->good(),"incomplete control output");
        }
    }
};

void record(Output& out,const std::string& prefix,char arm,const Policy& policy,
            const Measurement& result,const inheritance_trials::Events& grants,
            const yield_survey::Ranks& ranks,const yield_control::Stats& s) {
    auto& raw=out.raw;
    int commands=0,waits=0,early=0,earlyWait=0,t=0;
    for (const auto& pulse:result.history.pulses) {
        ++t;
        for (const auto& m:pulse.moves) {
            ++commands;
            waits+=m.from==m.to;
            if (t<=20) {++early; earlyWait+=m.from==m.to;}
            if (prefix=="old,new25_7,draw1," && t>=41 && t<=60 && (m.droplet==3 || m.droplet==4))
                out.example<<raw.serial<<','<<t<<','<<m.droplet<<','<<blockage::cell(m.from)<<','
                           <<blockage::cell(m.to)<<','<<yield_survey::rankOf(ranks,t,m.droplet)<<'\n';
        }
    }
    raw.runs<<raw.serial<<','<<prefix<<arm<<','<<result.log.finish<<','<<early<<','<<earlyWait
            <<','<<commands<<','<<waits<<','<<grants.size()<<'\n';
    for(const auto& [step,e]:grants) yield_survey::track(result.history,ranks,step,e,raw);
    out.stats<<raw.serial<<','<<policy.name<<','<<s.starts<<','<<s.swaps<<','<<s.planned
             <<','<<s.changed<<','<<s.completed<<','<<s.aborted<<'\n';
}

void compare(const Input& in,const std::string& level,const Policy& policy,Output& out,bool timed,int trigger) {
    const auto prefix=level+","+in.name+","+in.variant+",";
    out.raw.manifest<<prefix<<in.count<<','<<in.outcomes<<',';
    for (const auto& [name,p]:in.ports)
        out.raw.manifest<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(p);
    out.raw.manifest<<'\n';
    const int first=out.raw.serial+1;
    std::array<Run,4> refs;
    for (int round=0;round<=(timed?4:0);++round) {
        for (int j=0;j<4;++j) {
            const int index=(j+round)%4;
            const char arm="ABCD"[index];
            task_priority::Trial rank{arm=='D' && !trigger?Mode::Base:policy.mode};
            conflict::Trial timer{conflict::Mode::Baseline};
            yield_control::Controller control(arm=='C');
            if (arm=='B' || arm=='C') control.attach(rank,timer,trigger);
            yield_survey::Ranks ranks;
            if (!round) rank.observe=[&](int t,const auto& order,const Router&) {
                if (arm=='D' && t==trigger) rank.mode=Mode::Base;
                for (int k=0;k<int(order.size());++k) ranks[t].emplace(order[k],k);
            };
            Files none;
            inheritance_trials::Events grants;
            auto result=measure(in,hybrid_trials::arms.back(),{},none,nullptr,nullptr,
                                &timer,nullptr,nullptr,&grants,&rank);
            if (!round) {
                ++out.raw.serial;
                if (trigger && index) checkPrefix(refs[0],result.history,trigger);
                record(out,prefix,arm,policy,result,grants,ranks,control.stats);
                refs[index]=std::move(result.history);
            } else {
                dependency_trials::match(refs[index],result.history);
                require(!timer.times.empty() && timer.times.size()>=size_t(rank.calls),"missing timing");
                out.times<<first+index<<','<<round<<',';
                task_priority_trials::series(out.times,timer.times);
                out.times<<'\n';
            }
        }
    }
}

void run(const std::filesystem::path& folder,const std::string& mode) {
    const bool focus=mode=="focus" || mode=="handoff";
    require(focus || mode=="full","expected focus or full");
    std::filesystem::create_directories(folder);
    Output out(folder);
    delay_pilot::timelineEnabled=true;
    std::set<std::string> targets;
    std::map<std::string,int> triggers;
    if (mode=="handoff") {
        std::ifstream source(folder/"triggers.txt");
        std::string key;
        int t=0;
        while (source>>key>>t) triggers.emplace(key,t);
        require(triggers.size()==28,"missing replay triggers");
    }
    if (focus) {
        std::ifstream previous("survey_results/timeouts.csv");
        std::string row;
        std::getline(previous,row);
        while (std::getline(previous,row)) {
            const auto start=row.find(',')+1;
            auto end=start;
            for(int i=0;i<4;++i) end=row.find(',',end)+1;
            targets.insert(row.substr(start,end-start-1));
        }
        require(targets.size()==28,"missing archived failures");
    }
    const auto test=[&](const Input& in,const std::string& level) {
        const auto prefix=level+","+in.name+","+in.variant+",";
        for (auto p:task_priority_trials::methods) {
            if (focus ? targets.count(prefix+p.name)>0 : p.mode==Mode::Prior)
                compare(in,level,p,out,!focus,triggers.empty()?0:triggers.at(prefix+p.name));
        }
    };
    for (int first:{0,8,16,24}) for(int n:{9,12,15,25}) {
        if (first<16) {
            for(const auto& in:priority_trials::unseen(n,first)) test(in,"old");
        } else {
            for(const auto& in:yield_survey::fresh(n,first))
                for(int level:{0,1,2}) test(yield_survey::paired(in,level),std::to_string(level));
        }
        out.check();
        std::cout<<"first="<<first<<" n="<<n<<" runs="<<out.raw.serial<<std::endl;
    }
    require(out.raw.serial==(focus?112:2048),"wrong run count");
    delay_pilot::timelineEnabled=false;
}
} // namespace control_trials
