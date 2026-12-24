namespace preview_audit {
using namespace impact_trials;
using site_probe::Decision;
using preview_score::Selector;
using preview_score::Scene;
using site_probe::Timing;
using site_preview::series;
using Path=std::filesystem::path;

struct Case {
    Input input;
    std::string level;

    std::string prefix(char method) const {
        return input.name+","+input.variant+","+level+","+method+",";
    }
};

std::vector<Case> cases(const std::string& mode) {
    std::vector<Case> batch;
    for (int n:{9,12,15,25}) {
        for (int block=0;block<48;block+=8) {
            if (mode=="stalls" && block!=24) continue;
            if (mode=="timing" && block!=40) continue;
            const auto inputs=block<16?priority_trials::unseen(n,block):yield_survey::fresh(n,block);
            for (const auto& in:inputs) {
                if (block<16) batch.push_back({in,"old"});
                else for (int l=0;l<=2;++l) {
                    if (mode=="stalls" && !(l==2 && (in.name=="new9_25" || in.name=="new12_25" ||
                           in.name=="new25_25")) && !(l==1 && in.name=="new25_31")) continue;
                    batch.push_back({yield_survey::paired(in,l),std::to_string(l)});
                }
            }
        }
    }
    return batch;
}

// Each item in the trace is taken after execution. Goals come from the
// route log and remain available for droplets that finished in this tick.
void trace(const Case& c,char method,const Measurement& r,std::ostream& out) {
    const auto prefix=c.prefix(method);
    int step=0;
    for (const auto& p:r.history.pulses) {
        ++step;
        out<<prefix<<step<<',';
        for (auto m:p.moves) out<<m.droplet<<'/'<<m.from.x<<'/'<<m.from.y<<'/'<<m.to.x<<'/'<<m.to.y<<' ';
        out<<',';
        for (auto [id,pos]:p.positions) out<<id<<'/'<<pos.x<<'/'<<pos.y<<' ';
        out<<',';
        series(out,p.starts);
        out<<',';
        series(out,p.completions);
        out<<'\n';
    }
}

void stalls(const Path& dir,const std::vector<Case>& batch) {
    std::ofstream summary(dir/"replay.csv"), routes(dir/"targets.csv"), pulses(dir/"pulses.csv");
    summary<<"layout,variant,level,method,finish,commands,waits,ops,routes\n";
    routes<<"layout,variant,level,method,id,op,module,x,y,issued,arrival,moved,idle,start,finish\n";
    pulses<<"layout,variant,level,method,tick,moves,positions,starts,completions\n";
    for (const auto& c:batch) for (char m:std::string("ABCDEF")) {
        const site_preview::Sample trial(c.input,m);
        const auto& log=trial.result.log;
        auto [commands,waits]=site_replay::totals(log);
        summary<<c.prefix(m)<<log.finish<<','<<commands<<','<<waits<<','<<log.operations.size()
               <<','<<log.routes.size()<<'\n';
        for (const auto& [id,t]:log.routes) {
            const auto& op=log.operations.at(t.operation);
            routes<<c.prefix(m)<<id<<','<<t.operation<<','<<op.module<<','<<t.target.x<<','<<t.target.y
                  <<','<<t.issued<<','<<t.arrival<<','<<t.moved<<','<<t.idle<<','<<op.start<<','<<op.finish<<'\n';
        }
        if (log.finish<0) trace(c,m,trial.result,pulses);
    }
    require(summary.good() && routes.good() && pulses.good(),"trace write failed");
}

struct Options {
    task_priority::Trial* ranking=nullptr;
    Pause pause{};
};

template<class Policy>
Measurement simulate(const Input& input,Policy& policy,Timing& timing,Options options={}) {
    Files none;
    site_probe::Probe probe;
    probe.online=std::ref(policy);
    site_probe::Scope scope(probe);
    struct Guard {
        ~Guard() {site_probe::timer=nullptr;}
    } guard;
    site_probe::timer=&timing;
    return measure(input,hybrid_trials::arms.back(),options.pause,none,
                   nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,options.ranking);
}

void timing(const Path& dir,const std::vector<Case>& batch) {
    std::ofstream out(dir/"timing.csv");
    out<<"layout,variant,level,method,round,finish,decisions,triggered,changed,wave,cycles,placement\n";
    const std::string methods="BDHG";
    int i=0;
    for (const auto& c:batch) {
        const auto& in=c.input;
        if (i%48==0) {
            for (auto m:methods) {
                window_policy::Online warm(m,in.side,in.review);
                Timing clock;
                simulate(in,warm,clock);
            }
            std::cout<<"timing "<<in.count<<std::endl;
        }
        std::map<char,Run> seen;
        for (int round=0;round<2;++round) for (int j=0;j<4;++j) {
            const char m=methods[(i+(round?3-j:j))%4];
            window_policy::Online policy(m,in.side,in.review);
            Timing clock;
            auto result=simulate(in,policy,clock);
            if (round) dependency_trials::match(seen.at(m),result.history);
            else seen.emplace(m,std::move(result.history));
            out<<c.prefix(m)<<round<<','<<result.log.finish<<','<<policy.simple.decisions<<','
               <<policy.triggered<<','<<policy.changed<<',';
            series(out,clock.firstWave);
            out<<',';
            series(out,clock.cycles);
            out<<',';
            series(out,clock.placement);
            out<<'\n';
        }
        ++i;
    }
    require(i==192 && out.good(),"incomplete timing");
}

void stress(const Path& dir,const std::vector<Case>& batch) {
    std::ofstream out(dir/"stress.csv");
    out<<"layout,variant,level,method,finish,decisions,triggered,changed\n";
    for (const auto& c:batch) for (char m:std::string("BDHG")) {
        window_policy::Online policy(m,c.input.side,c.input.review);
        Timing clock;
        auto result=simulate(c.input,policy,clock);
        out<<c.prefix(m)<<result.log.finish<<','<<policy.simple.decisions<<','
           <<policy.triggered<<','<<policy.changed<<'\n';
    }
    require(batch.size()==8 && out.good(),"incomplete stress test");
}

} // namespace preview_audit
#include "window_trace.inc"
namespace preview_audit {
void run(const Path& dir,const std::string& mode) {
    std::filesystem::create_directories(dir);
    delay_pilot::timelineEnabled=true;
    const auto batch=cases(mode=="swaps" || mode=="stress"?"stalls":mode);
    if (mode=="stalls") stalls(dir,batch);
    else if (mode=="timing") timing(dir,batch);
    else if (mode=="windows") windows(dir,batch);
    else if (mode=="swaps") replacements(dir,batch);
    else if (mode=="stress") stress(dir,batch);
    else throw std::invalid_argument("unknown audit mode");
    delay_pilot::timelineEnabled=false;
}
} // namespace preview_audit
