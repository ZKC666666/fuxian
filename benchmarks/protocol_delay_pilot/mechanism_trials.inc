// Observe only active route requests. Predictions are made before any outcome is read.
namespace mechanism_trials {
using namespace horizon_model;
using order_trials::Event;
using order_trials::Trial;
using preview_audit::Case;
using preview_audit::Path;

struct Projection {
    Rollout path;
    std::array<int,16> waits{};
    explicit Projection(const Snapshot& scene):path(scene) {}

    std::array<int,16> advance(int h) {
        const auto& scene=path.s;
        if(h>1) path.advance(true);
        else audit(scene,scene.past,scene.start,path.position);
        std::array<int,16> ready{};
        for(size_t i=0;i<scene.moving;++i) {
            const auto& body=scene.bodies[i];
            const int j=body.job;
            if(!path.arrived[i] && path.position[i]==body.goal) path.arrived[i]=h;
            if(j<0) continue;
            if(!path.arrived[i] && path.position[i]==path.previous[i]) ++waits[j];
            const auto cost=body.field->at(cell(path.position[i]));
            ready[j]=std::max(ready[j],path.arrived[i]?path.arrived[i]:h+(cost==infinity?901:cost));
        }
        return ready;
    }
};

struct Signal {
    int depth,third=0,own=0,peak=0,helped=0,hurt=0,wait=0;
};

std::vector<Signal> compare(const Snapshot& scene,const Event& e) {
    Projection ref(scene),swap(scene);
    swap.path.position[scene.indexOf(e.first)]=e.fallback1;
    swap.path.position[scene.indexOf(e.second)]=e.preferred2;
    std::vector<Signal> result;
    for(int h=1;h<=8;++h) {
        const auto a=ref.advance(h),b=swap.advance(h);
        if(h!=4 && h!=8) continue;
        Signal s{h};
        s.peak=*std::max_element(a.begin(),a.end())-*std::max_element(b.begin(),b.end());
        for(int j=0;j<16;++j) {
            const int gain=a[j]-b[j];
            if(j==(e.first-1)/2 || j==(e.second-1)/2) s.own+=gain;
            else {
                s.third+=gain;
                s.helped+=gain>0;
                s.hurt+=gain<0;
                s.wait+=ref.waits[j]-swap.waits[j];
            }
        }
        result.push_back(s);
    }
    return result;
}

struct Scan {
    order_trials::Probe probe;
    std::vector<std::vector<Signal>> predictions;
    cycle_probe::Hook hook(int n) {
        return [this,n](const Router& r,const auto& agents,auto& assignment) {
            int t=site_probe::timer->tick;
            if(t>20) return;
            const auto start=probe.choices.size();
            probe.hook()(t,agents,assignment);
            for(auto i=start;i<probe.choices.size();++i) {
                const auto& e=probe.choices[i];
                if(std::max(e.first,e.second)>2*n) predictions.emplace_back();
                else predictions.push_back(compare(Snapshot(r,agents,assignment.destinations,n),e));
            }
        };
    }
};

std::vector<Event> eligible(const Trial& ref,int n,const order_trials::Probe& scan) {
    int cutoff=501;
    for(int i=2*n+1;i<=3*n;++i) {
        const int t=order_trials::arrival(ref.result.log,i);
        if(t) cutoff=std::min(cutoff,t);
    }
    std::vector<Event> selected;
    for(const auto& e:scan.choices)
        if(e.step<cutoff && e.step<=20 && std::max(e.first,e.second)<=2*n) selected.push_back(e);
    return selected;
}

void signals(const Path& root,const std::string& group) {
    const auto cases=swap_inputs::batch(group);
    if(group=="look") wave_trials::checkInputs(root.parent_path()/"lookahead_results"/group,cases);
    else swap_inputs::freezeGroup(root,group);
    std::ofstream out(root/(group+"_signals.csv"));
    out<<"layout,level,index,tick,a,b,h,third,own,peak,helped,hurt,wait\n";
    for(const auto& c:cases) if(c.input.variant=="draw0") {
        Scan scan;
        const int n=c.input.count;
        const Trial ref(c,'B',{},scan.probe.original(),nullptr,{},scan.hook(n));
        const Trial plain(c,'B');
        dependency_trials::match(plain.result.history,ref.result.history);
        auto events=eligible(ref,n,scan.probe);
        size_t index=0;
        for(size_t i=0;i<scan.probe.choices.size() && index<events.size();++i) {
            if(scan.predictions[i].empty()) continue;
            const auto& e=events[index++];
            const auto& p=scan.probe.choices[i];
            require(p.step==e.step && p.first==e.first && p.second==e.second,"incorrect preview order");
            for(const auto& s:scan.predictions[i])
                out<<c.input.name<<','<<c.level<<','<<index<<','<<e.step<<','<<e.first<<','<<e.second
                   <<','<<s.depth<<','<<s.third<<','<<s.own<<','<<s.peak<<','<<s.helped<<','
                   <<s.hurt<<','<<s.wait<<'\n';
        }
        require(index==events.size(),"missing observations");
    }
    out.flush();
    require(out.good(),"failed writing signals");
}

void validate(const Path& root,int part) {
    require(part>=0 && part<6,"invalid validation shard");
    const auto cases=swap_inputs::batch("unseen26");
    wave_trials::checkInputs(root/"unseen26",cases);
    std::ofstream out(root/("validation_"+std::to_string(part)+".csv"));
    out<<"layout,level,draw,outcomes,base,swaps\n";
    int done=0;
    for(auto c:cases) if(c.input.variant=="draw0") {
        order_trials::Probe scan;
        const Trial ref(c,'B',scan.hook(),scan.original());
        auto& input=c.input;
        const auto events=eligible(ref,input.count,scan);
        const int layout=std::stoi(input.name.substr(input.name.find('_')+1));
        std::mt19937 rng(927000000+input.count*100000+layout*2+(c.level=="random"));
        for(int d=0;d<32;++d) {
            for(auto& x:input.outcomes) x=rng()<3006477107u?'O':'W';
            if((d+done)%6!=part) continue;
            const Trial base(c,'B');
            if(!events.empty()) checkPrefix(ref.result.history,base.result.history,events.back().step);
            out<<input.name<<','<<c.level<<','<<d<<','<<input.outcomes<<','<<base.result.log.finish<<',';
            for(const auto& e:events) {
                order_trials::Probe pick;
                pick.target=&e;
                const Trial alt(c,'B',pick.hook(),pick.original());
                require(pick.swaps==1 && base.modules==alt.modules,"invalid swap");
                conflict_trials::checkChange(base.result.history,alt.result.history,e);
                out<<(&e==&events.front()?"":" ")<<alt.result.log.finish;
            }
            out<<'\n';
        }
        if(++done%8==0) std::cout<<done<<"/64"<<std::endl;
    }
    out.flush();
    require(out.good() && done==64,"incomplete validation");
}

void run(const Path& root,const std::string& mode) {
    delay_pilot::timelineEnabled=true;
    if(mode=="look" || mode=="unseen26") signals(root,mode);
    else validate(root,std::stoi(mode));
    delay_pilot::timelineEnabled=false;
}
} // namespace mechanism_trials
