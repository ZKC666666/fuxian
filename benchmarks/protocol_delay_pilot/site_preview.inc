namespace site_preview {
using namespace impact_trials;
using preview_score::Selector;

struct Sample {
    site_probe::Timing timing;
    Selector policy;
    Measurement result;

    Sample(const Input& in,char method, std::ostream* audit=nullptr,
           const std::string& level={}):policy{method,in.side,in.review} {
        Files none;
        site_probe::Probe probe;
        std::optional<site_probe::Scope> scope;
        if (method!='A') {
            probe.online=std::ref(policy);
            if (audit) probe.online=[&](const auto& d,const auto& all,const auto& tasks,const auto& blocks){
                auto chosen=policy(d,all,tasks,blocks);
                if (in.review && d.name.find("check_")!=0) return chosen;
                const auto& t=*site_probe::timer;
                const auto scene=preview_score::snapshot(in.side,d,all,tasks,blocks,t);
                auto simple=policy;
                simple.method=method=='E'?'B':'C';
                const auto baseline=simple(d,all,tasks,blocks);
                *audit<<level<<','<<in.name<<','<<in.variant<<','<<method<<','<<t.tick<<','<<d.operation
                      <<','<<chosen.id<<','<<baseline.id<<',';
                for (const auto& m:d.shortlist)
                    *audit<<(m.id==d.original?"":" ")<<m.id<<'='<<scene.lostProgress(m.center());
                *audit<<'\n';
                return chosen;
            };
            scope.emplace(probe);
        }
        struct Guard {
            ~Guard(){site_probe::timer=nullptr;}
        } guard;
        site_probe::timer=&timing;
        result=measure(in,hybrid_trials::arms.back(),{},none);
        timing.previous=nullptr;
        timing.live=nullptr;
        require(timing.firstWave.size()==2*in.count && timing.cycles.size()==timing.placement.size(),
                "incomplete placement trace");
        if (method!='A') require(policy.decisions>=in.count,"missing selection");
    }
};

template<class T>
void series(std::ostream& out,const std::vector<T>& values) {
    for (size_t i=0;i<values.size();++i) out<<(i?" ":"")<<values[i];
}

struct Output {
    std::ofstream runs,inputs;
    explicit Output(const std::filesystem::path& dir):runs(dir/"runs.csv"),inputs(dir/"inputs.csv") {
        inputs<<"level,layout,variant,n,outcomes,ports,base,commands,waits\n";
        runs<<"level,layout,variant,n,method,round,finish,commands,waits,decisions,changed,previews,positive,first,cycle_ns,placement_ns\n";
    }

    void record(const Input& in,const std::string& level,const Sample& s,int round) {
        const auto prefix=level+","+in.name+","+in.variant+","+std::to_string(in.count)+",";
        const auto& p=s.policy;
        const auto& log=s.result.log;
        const auto [commands,waits]=site_replay::totals(log);
        if (p.method=='A' && !round) {
            inputs<<prefix<<in.outcomes<<',';
            for (const auto& [name,point]:in.ports)
                inputs<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(point);
            inputs<<','<<log.finish<<','<<commands<<','<<waits<<'\n';
        }
        runs<<prefix<<p.method<<','<<round<<','<<log.finish<<','<<commands<<','<<waits<<','
            <<p.decisions<<','<<p.changed<<','<<p.previews<<','<<p.positive<<',';
        series(runs,s.timing.firstWave);
        runs<<',';
        series(runs,s.timing.cycles);
        runs<<',';
        series(runs,s.timing.placement);
        runs<<'\n';
        require(inputs.good() && runs.good(),"failed to write measurements");
    }
};

void compare(const Input& in,const std::string& level,int index,Output& out) {
    std::array<Run,6> reference;
    for (int round=0;round<2;++round) {
        for (int i=0;i<6;++i) {
            const int slot=(index+(round?5-i:i))%6;
            const char method=static_cast<char>('A'+slot);
            try {
                Sample sample(in,method);
                out.record(in,level,sample,round);
                if (!round) reference[slot]=std::move(sample.result.history);
                else dependency_trials::match(reference[slot],sample.result.history);
            } catch (const std::exception& e) {
                std::cerr<<in.name<<','<<level<<','<<in.variant<<','<<method<<" "<<e.what()<<std::endl;
                throw;
            }
        }
    }
}

void run(const std::filesystem::path& dir,int limit) {
    require(limit==0 || limit==48 || limit==-48,"use 0 for smoke, 48 for full or -48 for diagnostics");
    std::filesystem::create_directories(dir);
    std::optional<Output> out;
    std::ofstream audit;
    if (limit<0) {
        audit.open(dir/"scores.csv");
        audit<<"level,layout,variant,method,tick,operation,chosen,simple,losses\n";
    } else out.emplace(dir);
    delay_pilot::timelineEnabled=true;
    int index=0;
    for (int n:{9,12,15,25}) {
        for (int first=0;first<(limit?std::abs(limit):8);first+=8) {
            const auto inputs=first<16?priority_trials::unseen(n,first):yield_survey::fresh(n,first);
            if (!first && out) for (char m:std::string("ABCDEF")) Sample warmup(inputs.front(),m);
            auto evaluate=[&](const Input& in,const std::string& level) {
                if (out) compare(in,level,index,*out);
                else for (char m:{'E','F'}) {
                    Sample diagnostic(in,m,&audit,level);
                    require(audit.good(),"cannot write scores");
                }
                ++index;
            };
            for (const auto& in:inputs) {
                if (!limit && in.name!="new"+std::to_string(n)+"_0") continue;
                if (limit && first<16) evaluate(in,"old");
                else for (int l=0;l<3;++l)
                    evaluate(yield_survey::paired(in,l),std::to_string(l));
            }
            std::cout<<n<<" inputs processed "<<index<<std::endl;
        }
    }
    delay_pilot::timelineEnabled=false;
    require(index==(limit?896:24),"unexpected case count");
}
} // namespace site_preview
