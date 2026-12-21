namespace task_priority_trials {
using namespace impact_trials;
using task_priority::Mode;
struct Policy { const char* name; Mode mode; };
constexpr std::array<Policy,7> methods{{
    {"base",Mode::Base},{"distance",Mode::Distance},{"stage",Mode::Stage},
    {"fixed",Mode::Fixed},{"prior",Mode::Prior},{"known",Mode::Known},{"chain",Mode::Chain}
}};

struct Output {
    std::ofstream runs,inputs,chains;
    explicit Output(const std::filesystem::path& folder)
        : runs(folder/"runs.csv"),inputs(folder/"inputs.csv"),chains(folder/"chains.csv") {
        runs<<"layout,variant,method,round,finish,calls,changed,edges,searches,first,ns\n";
        inputs<<"layout,variant,n,outcomes,ports\n";
        chains<<"layout,variant,base_drop,block,producer,slot,critical\n";
    }
    void check() {
        for (auto* f:{&runs,&inputs,&chains}) {
            f->flush();
            require(f->good(),"incomplete priority output");
        }
    }
};

template<class Values>
void series(std::ostream& out,const Values& values) {
    bool first=true;
    for (auto v:values) { if (!first) out<<' '; out<<v; first=false; }
}

void compare(const Input& in,Output& out) {
    const auto prefix=in.name+","+in.variant+",";
    out.inputs<<prefix<<in.count<<','<<in.outcomes<<',';
    for (const auto& [name,p]:in.ports)
        out.inputs<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(p);
    out.inputs<<'\n';
    task_priority::Baseline baseline;
    std::array<Run,methods.size()> refs;
    for (int round=0;round<=static_cast<int>(methods.size());++round) {
        for (size_t j=0;j<methods.size();++j) {
            const auto index=(j+round)%methods.size();
            const auto method=methods[index];
            task_priority::Trial trial{method.mode};
            if (round==0 && method.mode==Mode::Base) trial.record=&baseline;
            if (method.mode==Mode::Known) trial.known=&in.outcomes;
            if (method.mode==Mode::Chain) trial.chain=&baseline;
            conflict::Trial timer{conflict::Mode::Baseline};
            Files none;
            inheritance_trials::Events transfers;
            auto result=measure(in,hybrid_trials::arms.back(),{},none,nullptr,nullptr,
                                &timer,nullptr,nullptr,&transfers,&trial);
            if (!round) {
                refs[index]=std::move(result.history);
                continue;
            }
            dependency_trials::match(refs[index],result.history);
            require(trial.calls>0 && !trial.first.empty() && trial.calls<=int(timer.times.size()),
                    "missing pre-assignment ranking");
            out.runs<<prefix<<method.name<<','<<round<<','<<result.log.finish<<','<<trial.calls
                    <<','<<trial.changed<<','<<transfers.size()<<','<<result.searches<<',';
            series(out.runs,trial.first);
            out.runs<<',';
            series(out.runs,timer.times);
            out.runs<<'\n';
        }
    }
    for (const auto& [key,id]:baseline.ids) {
        const auto& [block,producer,slot]=key;
        out.chains<<prefix<<id<<','<<block<<','<<producer<<','<<slot<<','<<baseline.critical.count(id)<<'\n';
    }
}

// Separate diagnostic replay of the timeout. Never include trace I/O in timings.
void audit(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    delay_pilot::timelineEnabled=true;
    int checked=0;
    for (const auto& in:priority_trials::unseen(25,0)) {
        if (in.name!="new25_7" || in.variant!="draw1") continue;
        for (const auto& method:methods) {
            if (method.mode!=Mode::Prior && method.mode!=Mode::Known) continue;
            const std::string name=method.name;
            std::ofstream trace(folder/(name+"_order.csv")),states(folder/(name+"_states.csv"));
            std::ofstream searches(folder/(name+"_searches.csv"));
            trace<<"step,rank,id,x,y,gx,gy,score_1e10\n";
            states<<"run,step,id,x,y,old_x,old_y,next_x,next_y,gx,gy,wait,cost,right,down,left,up\n";
            searches<<"run,step,id,early,length\n";
            dependency::Snapshot snapshot{states,1};
            snapshot.searches=&searches;
            task_priority::Trial trial{method.mode};
            trial.trace=&trace;
            if (method.mode==Mode::Known) trial.known=&in.outcomes;
            Files none;
            inheritance_trials::Events events;
            auto result=measure(in,hybrid_trials::arms.back(),{},none,nullptr,nullptr,
                                nullptr,nullptr,&snapshot,&events,&trial);
            std::ofstream grants(folder/(name+"_transfers.csv"));
            grants<<"step,root,requester,receiver,depth,wanted,proposed,baseline,actual\n";
            for (const auto& [t,e]:events) {
                const auto* m=decision_trials::moveOf(result.history,t,e.receiver);
                require(m!=nullptr,"missing transfer receiver");
                grants<<t<<','<<e.root<<','<<e.requester<<','<<e.receiver<<','<<e.depth<<','
                      <<blockage::cell(e.wanted)<<','<<blockage::cell(e.proposed)<<','
                      <<blockage::cell(e.baseline)<<','<<blockage::cell(m->to)<<'\n';
            }
            grants.flush();
            require(grants.good(),"failed transfer output");
            trace.flush(); states.flush(); searches.flush();
            require(trace.good() && states.good() && searches.good(),"failed diagnostic output");
            std::cout<<name<<" finish="<<result.log.finish<<" transfers="<<events.size()
                     <<" searches="<<result.searches<<std::endl;
            ++checked;
        }
    }
    require(checked==2,"missing diagnostic case");
    delay_pilot::timelineEnabled=false;
}

void run(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    Output out(folder);
    priority_trials::verifyEstimator();
    delay_pilot::timelineEnabled=true;
    for (int first:{0,8}) for (int n:{9,12,15,25}) {
        for (const auto& in:priority_trials::unseen(n,first)) compare(in,out);
        out.check();
        std::cout<<"Verified first layout="<<first<<" groups="<<n<<std::endl;
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace task_priority_trials
