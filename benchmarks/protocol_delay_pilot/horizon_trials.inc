#include "horizon_model.inc"

namespace horizon_trials {
using order_trials::Trial;
using order_trials::Event;
using preview_audit::Case;
using preview_audit::Path;

struct Prediction {
    Event event;
    horizon_model::Scores original,alternate;
};

struct Policy {
    int jobs,depth;
    bool census;
    order_trials::Probe scan;
    std::vector<Prediction> observations;
    int chosen=0;
    Event change{};
    std::vector<int> ticks;
    std::vector<long long> costs;

    Policy(int n,int h,bool offline):jobs(n),depth(h),census(offline) {
        ticks.reserve(64);
        costs.reserve(64);
    }

    swap_trials::StepObserver before() {
        return [this](int t,const auto&,const auto& result) {
            if(t<=20 && !chosen) scan.before=result.destinations;
        };
    }

    cycle_probe::Hook hook() {
        return [this](const Router& r,const auto& agents,auto& assignment) {
            const int t=site_probe::timer->tick;
            if(t>20 || chosen) return;
            scan.choices.clear();
            scan.hook()(t,agents,assignment);
            for(const auto& e:scan.choices) {
                if(e.first>2*jobs || e.second>2*jobs) continue;
                const auto start=site_probe::Clock::now();
                const horizon_model::Snapshot scene(r,agents,assignment.destinations,jobs);
                const auto i=scene.indexOf(e.first),j=scene.indexOf(e.second);
                horizon_model::Rollout original(scene),alternate(scene);
                alternate.position[i]=e.fallback1;
                alternate.position[j]=e.preferred2;
                const auto a=original.run(depth,census);
                const auto b=alternate.run(depth,census);
                const bool swap=b[depth]<a[depth];
                costs.push_back(site_probe::elapsed(start));
                ticks.push_back(t);
                if(census) observations.push_back({e,a,b});
                else if(swap) {
                    chosen=static_cast<int>(ticks.size());
                    change=e;
                    assignment.destinations[i]=e.fallback1;
                    assignment.destinations[j]=e.preferred2;
                    return;
                }
            }
        };
    }
};

void evaluate(std::ostream& out,const Case& c) {
    Policy policy(c.input.count,16,true);
    const Trial reference(c,'B'),observed(c,'B',{},policy.before(),nullptr,{},policy.hook());
    dependency_trials::match(reference.result.history,observed.result.history);
    int cutoff=501;
    for(int i=2*c.input.count+1;i<=3*c.input.count;++i) {
        const int t=order_trials::arrival(reference.result.log,i);
        if(t>0) cutoff=std::min(cutoff,t);
    }
    int k=0;
    for(const auto& p:policy.observations) {
        ++k;
        const auto& e=p.event;
        for(int h:horizon_model::depths) {
            const auto a=p.original[h],b=p.alternate[h];
            out<<c.prefix('P')<<k<<','<<e.step<<','<<e.first<<','<<e.second<<','<<cutoff<<','
               <<h<<','<<a.first<<','<<a.second<<','<<b.first<<','<<b.second<<'\n';
        }
    }
}

void timed(std::ostream* out,const Case& c,const Trial& ref,int h,int round) {
    Policy policy(c.input.count,h,false);
    const Trial t=h?Trial(c,'B',{},policy.before(),nullptr,{},policy.hook()):Trial(c,'B');
    if(policy.chosen) conflict_trials::checkChange(ref.result.history,t.result.history,policy.change);
    else dependency_trials::match(ref.result.history,t.result.history);
    require(ref.modules==t.modules,"initial assignment changed");
    if(!out) return;
    *out<<c.prefix('T')<<h<<','<<round<<','<<t.result.log.finish<<','<<policy.chosen<<',';
    site_preview::series(*out,t.clock.cycles);
    *out<<',';
    site_preview::series(*out,policy.ticks);
    *out<<',';
    site_preview::series(*out,policy.costs);
    *out<<'\n';
}

void run(const Path& root,const std::string& mode) {
    const auto batch=swap_inputs::batch("look");
    wave_trials::checkInputs(root/"look",batch);
    delay_pilot::timelineEnabled=true;
    std::ofstream out;
    if(mode=="census") {
        out.open(root/"predictions.csv");
        out<<"layout,variant,level,method,index,tick,a,b,first_detect,h,rmax,rsum,smax,ssum\n";
        for(const auto& c:batch) evaluate(out,c);
    } else {
        require(mode=="timing","unknown window experiment");
        out.open(root/"timed.csv");
        out<<"layout,variant,level,method,h,round,finish,chosen,cycles_ns,ticks,preview_ns\n";
        const std::array<int,6> depths={0,1,2,4,8,16};
        for(int round=0;round<3;++round) {
            int jobs=0,k=0;
            for(const auto& c:batch) {
                const Trial ref(c,'B');
                if(c.input.count!=jobs) {
                    jobs=c.input.count;
                    for(int h:depths) timed(nullptr,c,ref,h,round);
                }
                for(size_t i=0;i<depths.size();++i)
                    timed(&out,c,ref,depths[(i+k+round*2)%depths.size()],round);
                if(++k%64==0) std::cout<<"round "<<round<<" cases "<<k<<std::endl;
            }
        }
    }
    out.flush();
    require(out.good(),"horizon output failed");
    delay_pilot::timelineEnabled=false;
}
} // namespace horizon_trials
