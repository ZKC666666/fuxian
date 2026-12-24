// One early intervention. Existing hybrid recovery and priority rules remain
// active; a stale or unsafe continuation is discarded before issuing commands.
namespace onset_trials {
using order_trials::Trial;
using preview_audit::Case;
using preview_audit::Path;
using cycle_recovery::Plan;

struct Site {
    std::string layout,level,state;
    int draw,id,start,age,mask;
    int trigger() const {return start+age;}
};

struct Attempt {
    Site site;
    char method;
    Plan plan;
    int offered=0,applied=0,peer=0,change=0;
    bool stopped=false;

    bool advance(const Router& r,const std::vector<PibtAgent>& agents,PibtAssignment& assignment) {
        const auto before=assignment.destinations;
        if(!plan.apply(r,agents,assignment)) return false;
        ++applied;
        if(before!=assignment.destinations) ++change;
        return true;
    }

    void begin(const Router& r,const std::vector<PibtAgent>& agents,PibtAssignment& assignment) {
        const int id=site.id;
        if(method=='S') {
            plan=cycle_recovery::single(r,{0,{id}},false);
            if(!plan.mover) return;
            offered=1;
            if(!advance(r,agents,assignment)) stopped=true;
            return;
        }
        const auto& tasks=StallObserver::liveTasks(r);
        for(const auto& [b,task]:tasks) {
            if(b==id || task.target==tasks.at(id).target) continue;
            if(cycle_recovery::distance(StallObserver::positions(r).at(id),
                                        StallObserver::positions(r).at(b))>2) continue;
            cycle_recovery::Group pair{0,{std::min(id,b),std::max(id,b)}};
            plan=cycle_recovery::yield(r,pair,id);
            if(!plan.mover) continue;
            require(plan.requester==id && plan.mover==b,"invalid yielding pair");
            offered=1;
            if(advance(r,agents,assignment)) {
                peer=b;
                return;
            }
        }
        stopped=true;
    }

    cycle_probe::Hook hook() {
        return [this](const Router& r,const auto& agents,auto& assignment) {
            const int offset=site_probe::timer->tick-site.trigger();
            if(offset<0 || offset>=4 || stopped) return;
            if(!offset) {
                auto it=std::find_if(agents.begin(),agents.end(),[&](const auto& a){return a.droplet==site.id;});
                require(it!=agents.end() && assignment.destinations.at(it-agents.begin())==it->current,
                        "inconsistent trigger");
                begin(r,agents,assignment);
            } else if(applied && !plan.path.empty() && !advance(r,agents,assignment)) stopped=true;
        };
    }
};

int resume(const Trial& t,const Site& s) {
    const auto& pulses=t.result.history.pulses;
    for(size_t i=s.start-1;i<pulses.size();++i)
        for(const auto& m:pulses[i].moves)
            if(m.droplet==s.id && !(m.from==m.to)) return int(i)+1;
    throw std::logic_error("selected droplet never resumed");
}

void emit(std::ostream& out,const Site& s,const Trial& trial,const Attempt& intervention) {
    require(trial.result.log.finish>0,"incomplete treatment run");
    out<<s.layout<<','<<s.level<<','<<s.draw<<','<<s.id<<','<<s.start<<','<<s.age<<','
       <<s.state<<','<<intervention.method<<','<<resume(trial,s)<<','
       <<trial.result.log.routes.at(s.id).arrival<<','<<trial.result.log.finish<<','
       <<intervention.offered<<','<<intervention.applied<<','<<intervention.change<<','
       <<intervention.peer<<'\n';
}

void evaluate(std::ostream& out,const Case& c,const std::vector<Site>& sites) {
    const Trial base(c,'B');
    for(const auto& s:sites) {
        const int next=resume(base,s);
        require(next>=s.trigger(),"shorter than recorded prefix");
        emit(out,s,base,Attempt{s,'R'});
        for(char method:{'S','J'}) {
            Attempt intervention{s,method};
            // Baseline already moves at this tick. No extra action in either arm.
            if(next==s.trigger()) {
                emit(out,s,base,intervention);
                continue;
            }
            const Trial t(c,'B',{},{},nullptr,{},intervention.hook());
            require(t.modules==base.modules,"initial assignment changed");
            checkPrefix(base.result.history,t.result.history,s.trigger()-1);
            if(!intervention.change) dependency_trials::match(base.result.history,t.result.history);
            emit(out,s,t,intervention);
        }
    }
}

void run(const Path& root,int part) {
    require(part>=0 && part<4,"expected shard 0 through 3");
    std::ifstream in(root/"sample.txt");
    std::map<std::tuple<std::string,std::string,int>,std::vector<Site>> sites;
    Site s;
    while(in>>s.layout>>s.level>>s.draw>>s.id>>s.start>>s.age>>s.state>>s.mask)
        sites[{s.layout,s.level,s.draw}].push_back(s);
    require(in.eof() && sites.size()==128,"missing manifest");
    std::ofstream out(root/("arms_"+std::to_string(part)+".csv"));
    out<<"layout,level,draw,id,start,age,state,arm,resume,arrival,finish,offered,steps,changed,peer\n";
    delay_pilot::timelineEnabled=true;
    const auto batch=swap_inputs::batch("unseen26");
    wave_trials::checkInputs(root.parent_path()/"mechanism_results"/"unseen26",batch);
    int w=0;
    for(auto c:batch) if(c.input.variant=="draw0" && (w++%4)==part) {
        auto& x=c.input;
        const int layout=std::stoi(x.name.substr(x.name.find('_')+1));
        std::mt19937 rng(927000000+x.count*100000+layout*2+(c.level=="random"));
        for(int d=0;d<=16;++d) {
            for(auto& tx:x.outcomes) tx=rng()<3006477107u?'O':'W';
            if(d==0 || d==16) evaluate(out,c,sites.at({x.name,c.level,d}));
        }
        out.flush();
        std::cout<<w<<"/64"<<std::endl;
    }
    require(w==64 && out.good(),"incomplete action replay");
    delay_pilot::timelineEnabled=false;
}
} // namespace onset_trials
