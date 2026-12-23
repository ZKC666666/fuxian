namespace detour_trials {
using namespace impact_trials;
using preview_audit::Case;
using preview_audit::Path;
using site_preview::series;
using detour_choices::Log;
using cycle_trials::RetrySolo;

// Pair opposite edges by coordinate or by permutation. No terminal,
// input coordinate or branch outcome is added or removed.
Input stress(Input in,bool shuffle,int index) {
    in=yield_survey::paired(in,0);
    std::mt19937 rng(8100000+in.count*100+index);
    for (int axis:{0,2}) {
        std::array<std::vector<int>,2> ids;
        for (int i=axis;i+1<in.count;i+=4) {
            ids[0].push_back(i);
            ids[1].push_back(i+1);
        }
        for (auto& edge:ids) {
            std::sort(edge.begin(),edge.end(),[&](int a,int b){
                auto p=in.ports.at(yield_survey::source(in,a,'a'));
                auto q=in.ports.at(yield_survey::source(in,b,'a'));
                return axis?p.x<q.x:p.y<q.y;
            });
        }
        if (shuffle) std::shuffle(ids[1].begin(),ids[1].end(),rng);
        else std::reverse(ids[1].begin(),ids[1].end());
        for (size_t j=0;j<ids[0].size();++j)
            std::swap(in.ports.at(yield_survey::source(in,ids[0][j],'b')),
                      in.ports.at(yield_survey::source(in,ids[1][j],'b')));
    }
    return in;
}

void compact(Input& in,int idx) {
    in.side=30;
    in.modules=4;
    std::mt19937 rng(9100000+100*in.count+idx);
    for (int edge=0;edge<4;++edge) {
        std::array<int,6> slots{3,7,11,15,19,23};
        std::shuffle(slots.begin(),slots.end(),rng);
        for (int i=edge;i<in.count;i+=4) for (char leg:{'a','b'}) {
            const int p=slots.at(i/4)+(leg=='b'?2:0);
            Point border[]={{0,p},{29,p},{p,0},{p,29}};
            in.ports.at(yield_survey::source(in,i,leg))=border[edge];
        }
    }
}

std::vector<Case> cases(bool hard,bool dense,bool prediction=false) {
    std::vector<Case> result;
    int start=dense?3000:hard?1000:56;
    if (prediction) start=dense?4000:hard?2000:200;
    const int count=prediction && !dense?16:32;
    const auto sizes=dense?std::vector<int>{15,16}:std::vector<int>{9,12,15,25};
    for (int n:sizes) for (int block=start;block<start+count;block+=8)
        for (auto in:yield_survey::fresh(n,block)) {
            int idx=std::stoi(in.name.substr(in.name.find('_')+1));
            // Layout 3021 duplicated the physical footprint of 3006.
            // Use the next unused geometry seed, retaining its two branch draws.
            if (dense) compact(in,n==15 && idx==3021?3032:idx);
            if (hard) {
                auto crossed=stress(in,false,idx);
                auto random=stress(in,true,idx);
                for (int salt=1;random.ports==crossed.ports;++salt) {
                    require(salt<=100,"duplicate stress wiring");
                    random=stress(in,true,idx+salt*10000);
                }
                result.push_back({crossed,"reverse"});
                result.push_back({random,"random"});
            } else for (int l=0;l<3;++l) result.push_back({yield_survey::paired(in,l),std::to_string(l)});
        }
    require(result.size()==(dense?256:hard?512:768)*count/32,"case count");
    return result;
}

std::string manifest(const std::vector<Case>& batch) {
    std::ostringstream out;
    out<<"layout,variant,level,n,outcomes,ports\n";
    for (const auto& c:batch) {
        const auto& in=c.input;
        out<<in.name<<','<<in.variant<<','<<c.level<<','<<in.count<<','<<in.outcomes<<',';
        for (const auto& [id,p]:in.ports)
            out<<(id==in.ports.begin()->first?"":" ")<<id<<'='<<blockage::cell(p);
        out<<'\n';
    }
    return out.str();
}

struct Sample {
    site_probe::Timing timing;
    RetrySolo retry{true,1};
    cycle_recovery::Controller yield{'Y'};
    Measurement result;

    Sample(const Case& c,char site,char router,Log* log=nullptr) {
        preview_score::Selector choice{site,c.input.side,c.input.review};
        RetrySolo::Choice inspect=[&](int t,const auto& r,const auto& g,const auto& local,auto& plan) {
            log->inspect(t,r,g,local,plan);
        };
        if (log) retry.inspect=&inspect;
        cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assignment) {
            const int tick=timing.tick;
            if (router=='Y') {
                yield.act(tick,r,agents,assignment);
                return;
            }
            const auto before=retry.plan.mover;
            const auto previous=retry.last;
            const auto count=log?log->events.size():0;
            retry.act(tick,r,agents,assignment);
            if (!log || log->events.empty()) return;
            if (before && previous+1!=tick) log->events.at(count-1).stop=previous;
            auto& e=log->events.back();
            if (e.selected && !e.stop && !retry.plan.mover) {
                e.stop=tick;
                const auto& route=StallObserver::liveTasks(r).at(e.selected);
                for (size_t i=0;i<agents.size();++i)
                    if (agents[i].droplet==e.selected && assignment.destinations[i]==route.target)
                        e.completed=true;
            }
        };
        cycle_probe::Scope scope(router=='R'?nullptr:&hook,nullptr);
        result=preview_audit::simulate(c.input,choice,timing);
        retry.inspect=nullptr;
    }
};

struct Output {
    std::ofstream runs,events,alternates,failures,routes;

    explicit Output(const Path& dir):runs(dir/"runs.csv"),events(dir/"events.csv"),
        alternates(dir/"alternates.csv"),failures(dir/"pulses.csv"),routes(dir/"unfinished.csv") {
        const std::string prefix="layout,variant,level,site,";
        runs<<prefix<<"R,N,M,E,Y_failure,tries,changes,commands,waits,wave,r_ns,n_ns\n";
        events<<prefix<<"index,tick,period,core,local,options,N,M,E,stop,completed,replayed\n";
        alternates<<prefix<<"index,tick,forced,finish,changes,stop,completed\n";
        failures<<prefix<<"tick,moves,positions,starts,completions\n";
        routes<<prefix<<"id,op,x,y,issued,moved,idle\n";
    }

    void check() {
        require(runs.good() && events.good() && alternates.good() && failures.good() && routes.good(),
                "result stream failed");
    }
};

int online(const Case& c,char site,const Log& log,int finish,char policy) {
    const bool differs=std::any_of(log.events.begin(),log.events.end(),[&](const auto& e) {
        return e.choose(policy)!=e.original;
    });
    if (!differs) return finish;
    Log other{policy};
    Sample changed(c,site,'N',&other);
    return changed.result.log.finish;
}

void replay(const Case& c,char site,Output& out,const Sample& baseline,const Log& log) {
    const auto prefix=c.prefix(site);
    int attempts=0;
    for (size_t i=0;i<log.events.size();++i) {
        const auto& e=log.events[i];
        const bool test=e.original && ++attempts<=12;
        out.events<<prefix<<i<<','<<e.tick<<','<<e.period<<',';
        series(out.events,e.members);
        out.events<<',';
        series(out.events,e.local);
        out.events<<',';
        std::vector<int> others{0};
        for (auto o:e.options) {
            out.events<<o.id<<'/'<<o.length<<'/'<<o.extra<<'/'<<o.radius<<' ';
            if (o.id!=e.original) others.push_back(o.id);
        }
        out.events<<','<<e.original<<','<<e.choose('M')<<','<<e.choose('E')<<','
                  <<e.stop<<','<<e.completed<<','<<test<<'\n';
        if (!test) continue;
        for (int forced:others) {
            Log change{'N',int(i),forced};
            Sample alt(c,site,'N',&change);
            checkPrefix(baseline.result.history,alt.result.history,e.tick-1);
            const auto& observed=change.events.at(i);
            require(observed.same(e) && observed.selected==forced,"inconsistent replay");
            out.alternates<<prefix<<i<<','<<e.tick<<','<<forced<<','<<alt.result.log.finish<<','
                          <<alt.retry.changed<<','<<observed.stop<<','<<observed.completed<<'\n';
        }
    }
}

void compare(const Case& c,char site,bool reverse,Output& out) {
    std::optional<Sample> r,n;
    if (reverse) n.emplace(c,site,'N');
    r.emplace(c,site,'R');
    if (!reverse) n.emplace(c,site,'N');
    require(r->timing.firstWave==n->timing.firstWave,"different first wave");
    const auto& base=n->result;
    const int finish=base.log.finish;
    if (!n->retry.changed) dependency_trials::match(r->result.history,base.history);
    Log log;
    if (n->retry.tries) {
        const Sample detailed(c,site,'N',&log);
        dependency_trials::match(base.history,detailed.result.history);
        require(log.events.size()==n->retry.tries,"event count differs");
        replay(c,site,out,*n,log);
    }
    int y=0;
    if (finish<0) {
        y=Sample(c,site,'Y').result.log.finish;
        preview_audit::trace(c,site,base,out.failures);
        for (const auto& [id,t]:base.log.routes) if (!t.arrival)
            out.routes<<c.prefix(site)<<id<<','<<t.operation<<','<<t.target.x<<','<<t.target.y<<','
                      <<t.issued<<','<<t.moved<<','<<t.idle<<'\n';
    }
    const auto [commands,waits]=site_replay::totals(base.log);
    out.runs<<c.prefix(site)<<r->result.log.finish<<','<<finish<<','
            <<online(c,site,log,finish,'M')<<','<<online(c,site,log,finish,'E')<<','<<y<<','
            <<n->retry.tries<<','<<n->retry.changed<<','<<commands<<','<<waits<<',';
    series(out.runs,n->timing.firstWave);
    out.runs<<',';
    series(out.runs,r->timing.cycles);
    out.runs<<',';
    series(out.runs,n->timing.cycles);
    out.runs<<'\n';
    out.check();
}

void run(const Path& root,const std::string& mode) {
    require(mode=="freeze" || mode=="normal" || mode=="stress" || mode=="dense" ||
            mode=="freeze-dense","unknown detour test set");
    delay_pilot::timelineEnabled=true;
    for (const std::string group:{"normal","stress","dense"}) {
        const bool freeze=mode=="freeze" || mode=="freeze-dense";
        if (freeze ? (mode=="freeze-dense")!=(group=="dense") : mode!=group) continue;
        auto batch=cases(group!="normal",group=="dense");
        const auto dir=root/group;
        std::filesystem::create_directories(dir);
        const auto file=dir/"inputs.csv";
        if (freeze) {
            std::ofstream output(file);
            output<<manifest(batch);
            require(output.good(),"input write");
            continue;
        }
        std::ifstream input(file);
        std::ostringstream frozen;
        frozen<<input.rdbuf();
        require(frozen.str()==manifest(batch),"input mismatch");
        Output out(dir);
        int j=0,last=0;
        for (const auto& c:batch) {
            if (c.input.count!=last) {
                last=c.input.count;
                std::cout<<mode<<" n="<<last<<std::endl;
                Sample warmR(c,'B','R'),warmN(c,'B','N');
            }
            for (char site:std::string("BC")) compare(c,site,(j%2==0)==(site=='B'),out);
            ++j;
        }
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace detour_trials
