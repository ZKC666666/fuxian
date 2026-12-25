namespace recheck_trials {
using namespace adaptive_trials;

std::vector<Case> fresh() {
    auto batch=inputs(42000);
    auto second=inputs(43000);
    batch.insert(batch.end(),second.begin(),second.end());
    return batch;
}

void testRequests() {
    checkRules();
    const Missed missed{5,1,2};
    Wait w;
    for(int t=1;t<=8;++t) {
        w.record(t,1,2,true);
        require(missed.valid(t+1,1,w)==(t>=5 && t<=7),"deferred window");
        require(!missed.valid(t+1,3,w) && !missed.valid(t+2,1,w),"wrong task or stale");
    }
    for(int change=0;change<3;++change) {
        Wait v;
        for(int t=1;t<=4;++t) v.record(t,1,2,true);
        v.record(change==2?6:5,change==1?3:1,change==0?3:2,true);
        require(!missed.valid(v.tick+1,v.task,v),"invalidated request");
    }
    Rechecks r;
    r.pending[5]=missed;
    r.size=1;
    r.clear();
    require(!r.pending[5].due && !r.size,"pending not cleared");
}

void measure(const Case& c,int index,std::ostream& runs,std::ostream& timing,std::ostream& stalls) {
    std::vector<int> wave;
    for(int j=0;j<4;++j) {
        const char arm="CEFG"[(index+j)%4];
        Policy policy{arm=='C'?'C':'E'};
        policy.reselect=arm=='F' || arm=='G';
        policy.defer=arm=='G';
        std::vector<long long> routing;
        routing.reserve(500);
        const onset_trials::Trial t(c,'B',{},{},nullptr,{},policy.hook(),&routing);
        if(!j) wave=t.modules;
        require(t.modules==wave,"different initial assignment");
        int finish=std::max(0,t.result.log.finish);
        require(t.clock.cycles.size()==size_t(finish?finish:500) && !routing.empty(),"missing timing");
        if(!finish) preview_audit::trace(c,arm,t.result,stalls);
        Delays d(t);
        const auto prefix=c.prefix(arm);
        runs<<prefix<<finish<<','<<d.moves<<','<<d.waits<<','<<d.ge10<<','<<d.ge20<<','<<d.ge30<<','<<d.peak;
        for(auto s:{policy.single,policy.pair})
            runs<<','<<s.tries<<','<<s.started<<','<<s.steps<<','<<s.changed;
        const auto& v=policy.checks;
        runs<<','<<v.failed<<','<<v.reselected<<','<<v.replaced<<','<<v.queued<<','<<v.valid
            <<','<<v.chosen<<','<<v.started<<'\n';
        timing<<prefix;
        site_preview::series(timing,routing);
        timing<<',';
        site_preview::series(timing,t.clock.cycles);
        timing<<'\n';
    }
}

bool regressionCase(const Case& c) {
    return c.level=="random" && (c.input.name=="new16_41005" ||
        (c.input.name=="new16_41001" && (c.input.variant=="draw8" || c.input.variant=="draw11")));
}

// Diagnostic replays are kept out of the performance sample.
void inspect(const Path& root) {
    delay_pilot::timelineEnabled=true;
    std::ofstream events(root/"rechecks.csv"),replay(root/"replay.csv");
    events<<"layout,variant,level,arm,tick,owner,id,age,action,delayed,failed,started,changed\n";
    replay<<"layout,variant,level,arm,finish,moves,waits,peak\n";
    for(bool old:{true,false}) {
        auto batch=old?inputs(41000):fresh();
        wave_trials::checkInputs(old?root.parent_path()/"adaptive_results":root,batch);
        std::ifstream selected(root/"inspect.txt");
        std::set<int> sites;
        int index;
        while(selected>>index) sites.insert(index);
        require(selected.eof(),"missing inspection list");
        for(int i=0;i<int(batch.size());++i) {
            const auto& c=batch[i];
            if(!old && !sites.count(i)) continue;
            for(char arm:std::string("EFG")) {
                Policy p{'E'};
                p.reselect=arm!='E';
                p.defer=arm=='G';
                cycle_probe::Hook hook=[&](const Router& r,const Agents& agents,PibtAssignment& assigned) {
                    const int tick=site_probe::timer->tick;
                    const int owner=p.active?p.active->site.id:0;
                    const auto prev=p.checks;
                    const auto w=p.waits;
                    const auto before=assigned.destinations;
                    const int starts=p.single.started+p.pair.started;
                    p.act(tick,r,agents,assigned);
                    const bool failed=p.checks.failed>prev.failed;
                    const bool delayed=p.checks.chosen>prev.chosen;
                    if(!delayed && p.checks.reselected==prev.reselected) return;
                    const int id=p.lastRequest;
                    const int op=StallObserver::liveTasks(r).at(id).operation;
                    const char action=delayed?'J':w[id].action('E',tick,op);
                    require(action && (delayed?prev.pending[id].valid(tick,op,w[id]):failed),"invalid replay");
                    events<<c.prefix(arm)<<tick<<','<<owner<<','<<id<<','<<w[id].age<<','<<action
                          <<','<<delayed<<','<<failed<<','<<(p.single.started+p.pair.started>starts)
                          <<','<<(assigned.destinations!=before)<<'\n';
                };
                const onset_trials::Trial t(c,'B',{},{},nullptr,{},hook);
                Delays d(t);
                replay<<c.prefix(arm)<<std::max(0,t.result.log.finish)<<','<<d.moves<<','<<d.waits<<','<<d.peak<<'\n';
            }
        }
    }
    require(bool(events.flush()) && bool(replay.flush()),"inspection failed");
    delay_pilot::timelineEnabled=false;
}

void run(const Path& root,const std::string& mode) {
    testRequests();
    if(mode=="inspect") return inspect(root);
    const bool old=mode=="regress";
    require(old || mode=="freeze" || mode=="run","unknown recheck mode");
    auto batch=old?inputs(41000):fresh();
    std::filesystem::create_directories(root);
    if(mode=="freeze") {
        std::ofstream f(root/"inputs.csv");
        f<<detour_trials::manifest(batch);
        require(bool(f.flush()),"manifest write");
        return;
    }
    wave_trials::checkInputs(old?root.parent_path()/"adaptive_results":root,batch);
    const auto dir=old?root/"regression":root;
    std::filesystem::create_directories(dir);
    std::ofstream runs(dir/"runs.csv"),timing(dir/"timing.csv"),stalls(dir/"stalls.csv");
    runs<<"layout,variant,level,arm,finish,moves,waits,ge10,ge20,ge30,peak,"
          "S_tries,S_started,S_steps,S_changed,J_tries,J_started,J_steps,J_changed,"
          "failed,reselected,replaced,queued,valid,chosen,started\n";
    timing<<"layout,variant,level,arm,routing,cycles\n";
    stalls<<"layout,variant,level,arm,tick,moves,positions,starts,completions\n";
    delay_pilot::timelineEnabled=true;
    std::ostringstream discard;
    if(!old) measure(inputs(41000).front(),0,discard,discard,discard);
    int count=0;
    for(const auto& c:batch) {
        if(old && !regressionCase(c)) continue;
        measure(c,count,runs,timing,stalls);
        if(++count%256==0) std::cout<<count<<" cases"<<std::endl;
    }
    require(count==(old?18:2048),"recheck size");
    require(bool(runs.flush()) && bool(timing.flush()) && bool(stalls.flush()),"failed to write recheck");
    delay_pilot::timelineEnabled=false;
    std::cout<<count*4<<" trials audited\n";
}
}
