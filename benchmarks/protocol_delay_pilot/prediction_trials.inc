namespace prediction_trials {
using namespace impact_trials;
using preview_audit::Case;
using preview_audit::Path;
using cycle_trials::RetrySolo;
using site_preview::series;

struct Trial {
    site_probe::Timing timing;
    RetrySolo retry{true,1};
    detour_prediction::Selector selector;
    Measurement result;
    int finish() const {return result.log.finish;}

    Trial(const Case& c,char site,char mode,bool record=false,int change=-1,int force=0)
        :selector{mode,c.input.review,record,change,force} {
        preview_score::Selector placement{site,c.input.side,c.input.review};
        RetrySolo::Choice choose=[&](int tick,const Router& r,const auto&,const auto& local,auto& plan) {
            selector.select(tick,r,*timing.currentDag,local,plan);
        };
        // Keep the original shortest-path implementation for the timed reference.
        if (mode!='N' || record) retry.selectPlan=&choose;
        cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assigned) {
            retry.act(timing.tick,r,agents,assigned);
        };
        cycle_probe::Scope scope(&hook,nullptr);
        result=preview_audit::simulate(c.input,placement,timing);
        retry.selectPlan=nullptr;
        timing.currentDag=nullptr;
    }
};

struct Output {
    std::ofstream runs,events;
    explicit Output(const Path& dir):runs(dir/"runs.csv"),events(dir/"events.csv") {
        runs<<"layout,variant,level,site,N,U,K,S,J,tries,j_tries,wave,n_ns,j_ns\n";
        events<<"layout,variant,level,site,index,tick,options,N,U,K,S,J,finish_N,finish_U,finish_K,finish_S,finish_J\n";
    }
};

void compare(const Case& c,char site,bool firstJ,Output& out) {
    std::optional<Trial> n,j;
    if (firstJ) j.emplace(c,site,'J');
    n.emplace(c,site,'N');
    if (!firstJ) j.emplace(c,site,'J');
    require(n->timing.firstWave==j->timing.firstWave,"initial placement changed");
    const auto prefix=c.prefix(site);
    std::set<char> changed;
    if (n->retry.tries) {
        const Trial log(c,site,'N',true);
        dependency_trials::match(n->result.history,log.result.history);
        const auto& all=log.selector.events;
        require(int(all.size())==n->retry.tries,"missing trigger");
        for (int i=0;i<int(all.size());++i) {
            const auto& e=all[i];
            out.events<<prefix<<i<<','<<e.tick<<',';
            for (auto f:e.options) {
                out.events<<f.id<<'/'<<f.length<<'/'<<f.opened<<'/'<<f.remaining<<'/'<<f.exposure<<' ';
            }
            // One replay per distinct recommendation. Resume N after this one choice.
            std::map<int,int> finishes{{e.choose('N'),n->finish()}};
            for (char m:std::string("NUKSJ")) {
                const int id=e.choose(m);
                out.events<<','<<id;
                if (id!=e.choose('N')) changed.insert(m);
                if (finishes.count(id)) continue;
                const Trial alt(c,site,'N',true,i,id);
                checkPrefix(n->result.history,alt.result.history,e.tick-1);
                const auto& observed=alt.selector.events.at(i);
                require(observed.tick==e.tick && observed.options==e.options,"decision state changed");
                finishes[id]=alt.finish();
            }
            for (char m:std::string("NUKSJ")) out.events<<','<<finishes.at(e.choose(m));
            out.events<<'\n';
        }
    }
    if (!changed.count('J')) dependency_trials::match(n->result.history,j->result.history);
    out.runs<<prefix<<n->finish();
    for (char m:std::string("UKS")) {
        const int finish=changed.count(m)?Trial(c,site,m).finish():n->finish();
        out.runs<<','<<finish;
    }
    out.runs<<','<<j->finish()<<','<<n->retry.tries<<','<<j->retry.tries<<',';
    series(out.runs,n->timing.firstWave);
    out.runs<<',';
    series(out.runs,n->timing.cycles);
    out.runs<<',';
    series(out.runs,j->timing.cycles);
    out.runs<<'\n';
    require(out.runs.good() && out.events.good(),"prediction write failed");
}

// Diagnostic only. Leave the frozen inputs and the timed runs unchanged.
void inspectFailures(const Path& root,const std::string& group) {
    const auto dir=root/group;
    const auto batch=detour_trials::cases(group!="normal",group=="dense",true);
    std::ifstream frozen(dir/"inputs.csv"),runs(dir/"runs.csv");
    std::ostringstream manifest;
    manifest<<frozen.rdbuf();
    require(manifest.str()==detour_trials::manifest(batch),"diagnostic input mismatch");
    std::string row;
    std::getline(runs,row);
    delay_pilot::timelineEnabled=true;
    const auto folder=dir/"diagnostic";
    std::optional<detour_trials::Output> out;
    for (const auto& c:batch) for (char site:std::string("BC")) {
        const auto prefix=c.prefix(site);
        require(std::getline(runs,row) && row.rfind(prefix,0)==0,"invalid trial order");
        if (row.compare(prefix.size(),3,"-1,")!=0) continue;
        if (!out) {
            std::filesystem::create_directories(folder);
            out.emplace(folder);
        }
        detour_trials::compare(c,site,false,*out);
    }
    delay_pilot::timelineEnabled=false;
}

void run(const Path& root,const std::string& group) {
    require(group=="normal" || group=="stress" || group=="dense","unknown prediction set");
    const auto batch=detour_trials::cases(group!="normal",group=="dense",true);
    const auto dir=root/group;
    std::ifstream input(dir/"inputs.csv");
    std::ostringstream frozen;
    frozen<<input.rdbuf();
    require(frozen.str()==detour_trials::manifest(batch),"prediction input mismatch");
    delay_pilot::timelineEnabled=true;
    Output out(dir);
    int last=0,index=0;
    for (const auto& c:batch) {
        if (last!=c.input.count) {
            last=c.input.count;
            std::cout<<group<<" n="<<last<<std::endl;
            Trial warmN(c,'B','N'),warmJ(c,'B','J');
        }
        for (char site:std::string("BC")) compare(c,site,(index%2==0)==(site=='B'),out);
        ++index;
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace prediction_trials
