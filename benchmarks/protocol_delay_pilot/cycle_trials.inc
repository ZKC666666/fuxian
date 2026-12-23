namespace cycle_trials {
using namespace impact_trials;
using preview_audit::Case;
using preview_audit::Path;
using site_preview::series;
using cycle_recovery::Controller;

struct Sample {
    site_probe::Timing time;
    Controller control;
    Measurement result;
    Sample(const Case& c,char site,char method):control{method} {
        preview_score::Selector choice{site,c.input.side,c.input.review};
        cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assigned){
            control.act(time.tick,r,agents,assigned);
        };
        cycle_probe::Scope scope(method=='R'?nullptr:&hook,nullptr);
        result=preview_audit::simulate(c.input,choice,time);
    }
};

void diagnose(const Case& c,char site,std::ostream& attempts,
              std::ostream& transfers,std::ostream& traces,const Run& reference) {
    cycle_probe::Audit log;
    std::vector<decision_probe::Search> searches;
    decision_probe::Replay replay;
    replay.searches=&searches;
    decision_probe::Scope searchScope(replay);
    site_probe::Timing time;
    preview_score::Selector choice{site,c.input.side,c.input.review};
    cycle_probe::Hook hook=[&](const Router& r,const auto& agents,auto& assigned) {
        for (const auto& t:r.transfersLastStep()) {
            auto a=std::find_if(agents.begin(),agents.end(),[&](auto& a){return a.droplet==t.receiver;});
            const auto next=assigned.destinations.at(a-agents.begin());
            transfers<<c.prefix(site)<<time.tick<<','<<t.root<<','<<t.requester<<','<<t.receiver<<','
                     <<t.depth<<','<<(t.proposed==next)<<','<<(a->current==next)<<','
                     <<cycle_recovery::distance(t.wanted,next)<<'\n';
        }
    };
    cycle_probe::Scope recording(&hook,&log);
    const auto run=preview_audit::simulate(c.input,choice,time);
    dependency_trials::match(reference,run.history);
    size_t cursor=0;
    for (auto a:log.attempts) {
        int length=-1;
        if (a.target) {
            const auto& s=searches.at(cursor++);
            require(s.id==a.id && s.step==a.tick,"search audit mismatch");
            length=s.length;
        }
        attempts<<c.prefix(site)<<a.tick<<','<<a.id<<','<<a.stalled<<','<<a.cycle<<','
                <<a.early<<','<<a.target<<','<<length<<'\n';
    }
    require(cursor==searches.size(),"unmatched search");
    if (run.log.finish<0) preview_audit::trace(c,site,run,traces);
}

std::vector<Case> inputs(const std::string& name) {
    if (name=="focus") return preview_audit::cases("stalls");
    if (name=="old") return preview_audit::cases("windows");
    if (name!="fresh") throw std::invalid_argument("expected focus, old or fresh");
    std::vector<Case> batch;
    for (int n:{9,12,15,25}) for (const auto& in:yield_survey::fresh(n,48))
        for (int level=0;level<3;++level)
            batch.push_back({yield_survey::paired(in,level),std::to_string(level)});
    return batch;
}

struct FilesOut {
    std::ofstream runs,events,manifest,attempts,transfers,traces;
    FilesOut(const Path& dir,bool detail):runs(dir/"runs.csv"),events(dir/"events.csv"),manifest(dir/"inputs.csv") {
        runs<<"layout,variant,level,site,method,round,finish,commands,waits,first_change,changed_ticks,groups,wave,cycles_ns\n";
        events<<"layout,variant,level,site,method,tick,period,ids,mover,requester,length,end,complete\n";
        manifest<<"layout,variant,level,n,outcomes,ports\n";
        if (!detail) return;
        attempts.open(dir/"attempts.csv");
        transfers.open(dir/"transfers.csv");
        traces.open(dir/"pulses.csv");
        attempts<<"layout,variant,level,site,tick,id,stalled,cycle,early,allowed,length\n";
        transfers<<"layout,variant,level,site,tick,root,requester,receiver,depth,executed,wait,clearance\n";
        traces<<"layout,variant,level,method,tick,moves,positions,starts,completions\n";
    }

    void record(const Case& c,char site,char method,int round,const Sample& s,bool timed) {
        const auto prefix=c.prefix(site)+method+",";
        const auto& controller=s.control;
        const auto [commands,waits]=site_replay::totals(s.result.log);
        runs<<prefix<<round<<','<<s.result.log.finish<<','<<commands<<','<<waits<<','
            <<controller.firstChange<<','<<controller.changes<<','<<controller.events.size()<<',';
        series(runs,s.time.firstWave);
        runs<<',';
        if (timed) series(runs,s.time.cycles);
        runs<<'\n';
        if (round) return;
        for (const auto& e:controller.events) {
            events<<prefix<<e.tick<<','<<e.period<<',';
            series(events,e.members);
            events<<','<<e.mover<<','<<e.requester<<','<<e.length<<','<<e.end<<','<<e.complete<<'\n';
        }
    }
};

} // namespace cycle_trials
#include "cycle_sensitivity.inc"
namespace cycle_trials {
void run(const Path& root,const std::string& name) {
    if (name=="expanded") {
        delay_pilot::timelineEnabled=true;
        for (const auto& set:{"focus","old","fresh"}) expanded(root,set);
        delay_pilot::timelineEnabled=false;
        return;
    }
    if (name=="sensitivity") {
        delay_pilot::timelineEnabled=true;
        sensitivity(root);
        delay_pilot::timelineEnabled=false;
        return;
    }
    const auto dir=root/name;
    std::filesystem::create_directories(dir);
    const bool timed=name!="old";
    delay_pilot::timelineEnabled=true;
    FilesOut out(dir,name=="focus");
    const std::string methods="RSPY";
    int index=0,lastSize=0;
    for (const auto& c:inputs(name)) {
        const auto& in=c.input;
        out.manifest<<in.name<<','<<in.variant<<','<<c.level<<','<<in.count<<','<<in.outcomes<<',';
        for (const auto& [id,p]:in.ports)
            out.manifest<<(id==in.ports.begin()->first?"":" ")<<id<<'='<<blockage::cell(p);
        out.manifest<<'\n';
        if (in.count!=lastSize) {
            lastSize=in.count;
            std::cout<<name<<" size "<<in.count<<std::endl;
            if (timed) for (char m:methods) Sample warmup(c,'B',m);
        }
        for (char site:std::string("BC")) {
            std::map<char,Run> seen;
            std::map<char,int> first;
            for (int round=0;round<(timed?2:1);++round) for (int j=0;j<4;++j) {
                const auto m=methods[(index+(round?3-j:j))%4];
                Sample trial(c,site,m);
                out.record(c,site,m,round,trial,timed);
                if (round) dependency_trials::match(seen.at(m),trial.result.history);
                else {
                    seen.emplace(m,std::move(trial.result.history));
                    first[m]=trial.control.firstChange;
                }
            }
            for (char m:std::string("SPY")) {
                if (first.at(m)) checkPrefix(seen.at('R'),seen.at(m),first.at(m)-1);
                else dependency_trials::match(seen.at('R'),seen.at(m));
            }
            if (name=="focus") diagnose(c,site,out.attempts,out.transfers,out.traces,seen.at('R'));
        }
        ++index;
    }
    require(index==(name=="focus"?8:timed?192:896),"missing cycle cases");
    require(out.runs.good() && out.events.good() && out.manifest.good() &&
            out.attempts.good() && out.transfers.good() && out.traces.good(),"cycle output failed");
    delay_pilot::timelineEnabled=false;
}
} // namespace cycle_trials
