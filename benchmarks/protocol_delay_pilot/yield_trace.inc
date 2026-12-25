// Diagnostic replays only. All unmodified decisions use the previous experiment's policy.
namespace yield_trace {
using namespace adaptive_trials;
using onset_trials::Trial;

struct Action {
    int begin, id, peer;
    char method;
    int end=0, first=0, changed=0;
};

struct Grid {
    std::vector<unsigned char> blocked;
    std::vector<int> region;
    DropletPositions now, previous;
    std::array<int,65> allowed{};
    // Holding the other commands fixed, list all drops violating current,
    // previous or simultaneous spacing for the transplanted command.
    std::string conflicts(int id,Point dest,const Pulse& pulse) const {
        auto next=now;
        for(auto& m:pulse.moves) next.at(m.droplet)=m.to;
        auto near=[&](Point p){return std::max(std::abs(dest.x-p.x),std::abs(dest.y-p.y))<2;};
        std::string result;
        for(auto [other,p]:now) if(other!=id) {
            std::string reason;
            if(near(p)) reason+="C";
            if(previous.count(other) && near(previous.at(other))) reason+="P";
            if(near(next.at(other))) reason+="N";
            if(!reason.empty()) {
                if(!result.empty()) result+=" ";
                result+=std::to_string(other)+reason;
            }
        }
        return result;
    }
    int status(int id,Point q) const {
        int index=30*q.y+q.x;
        if(blocked.at(index)) return 1;
        int tag=region.at(index);
        return allowed[id]!=-1 && tag && tag!=allowed[id]?2:0;
    }
};

struct Probe {
    Policy policy;
    int cutoff=500, interrupt=0;
    bool reopen=false;
    std::vector<Action> actions;
    int occupiedBy=0;
    std::map<int,Grid> grids;

    cycle_probe::Hook hook() {
        return [this](const Router& r,const Agents& agents,PibtAssignment& assigned) {
            const int tick=site_probe::timer->tick;
            auto& g=grids[tick];
            g.blocked=StallObserver::obstacles(r);
            g.now=StallObserver::positions(r);
            g.previous=StallObserver::previous(r);
            g.region=StallObserver::regions(r);
            require(g.blocked.size()==900,"grid size");
            for(auto& a:agents) g.allowed.at(a.droplet)=StallObserver::allowedRegion(r,a.droplet);
            if(tick>cutoff || policy.arm=='A') return;
            if(tick==interrupt) {
                require(policy.active && policy.last==tick-1,"expected busy slot");
                occupiedBy=actions.back().begin;
                policy.active.reset();
                if(!reopen) {
                    policy.last=tick;
                    policy.remember(tick,r,agents,assigned);
                    return;
                }
            }
            const auto before=assigned.destinations;
            const auto s=policy.single, j=policy.pair;
            policy.act(tick,r,agents,assigned);
            if(s.started!=policy.single.started || j.started!=policy.pair.started) {
                bool joint=j.started!=policy.pair.started;
                int peer=joint && policy.active ? policy.active->peer : 0;
                require(!joint || peer>0,"missing partner");
                actions.push_back({tick,policy.lastRequest,peer,joint?'J':'S'});
            }
            if(s.steps+j.steps!=policy.single.steps+policy.pair.steps) {
                auto& a=actions.back();
                a.end=tick;
                if(before!=assigned.destinations) {
                    if(!a.first) a.first=tick;
                    ++a.changed;
                }
            } else require(before==assigned.destinations,"unrecorded change");
        };
    }
};

struct Files {
    std::ofstream runs,actions,tasks,diffs;
    explicit Files(const Path& dir): runs(dir/"runs.csv"),actions(dir/"actions.csv"),
        tasks(dir/"tasks.csv"),diffs(dir/"divergence.csv") {
        runs<<"site,arm,finish,moves,waits,ge10,ge20,ge30,peak,S_tries,S_started,S_steps,S_changed,"
              "J_tries,J_started,J_steps,J_changed,occupied_by\n";
        actions<<"site,arm,begin,id,peer,method,end,first,changed,resumed\n";
        tasks<<"site,arm,task,issued,arr1,arr2,mixmod,mixstart,mixfinish,dissued,darr,dmod,"
               "dstart,dfinish,oissued,oarr,finish\n";
        diffs<<"site,base,arm,id,tick,old,new,old_in_new,new_in_old,against_new,against_old\n";
    }
    void save(int site,const std::string& arm,const Trial& t,const Probe& p) {
        const auto prefix=std::to_string(site)+","+arm+",";
        const auto& log=t.result.log;
        const int n=int(t.modules.size());
        Delays d(t);
        runs<<prefix<<std::max(0,log.finish)<<','<<d.moves<<','<<d.waits<<','<<d.ge10<<','
            <<d.ge20<<','<<d.ge30<<','<<d.peak;
        for(auto s:{p.policy.single,p.policy.pair})
            runs<<','<<s.tries<<','<<s.started<<','<<s.steps<<','<<s.changed;
        runs<<','<<p.occupiedBy<<'\n';
        int changes=0;
        for(auto a:p.actions) {
            int resumed=0;
            const auto& pulses=t.result.history.pulses;
            for(int j=a.begin-1;j<int(pulses.size()) && !resumed;++j)
                for(auto& m:pulses[j].moves)
                    if(m.droplet==a.id && !(m.from==m.to)) resumed=j+1;
            actions<<prefix<<a.begin<<','<<a.id<<','<<a.peer<<','<<a.method<<','<<a.end<<','
                   <<a.first<<','<<a.changed<<','<<resumed<<'\n';
            changes+=a.changed;
        }
        require(changes==p.policy.single.changed+p.policy.pair.changed,"change accounting");
        auto route=[&](int id) {
            auto it=log.routes.find(id);
            return it==log.routes.end()?impact::RouteTimes{}:it->second;
        };
        auto op=[&](int id) {
            return id?log.operations.at(id):impact::OperationTimes{};
        };
        for(int i=1;i<=n;++i) {
            auto a=route(2*i-1),b=route(2*i),det=route(2*n+i),out=route(3*n+i);
            auto m=op(a.operation),q=op(det.operation);
            require(a.operation==b.operation && a.issued==b.issued,"incorrect input pair");
            tasks<<prefix<<i<<','<<a.issued<<','<<a.arrival<<','<<b.arrival<<','<<m.module<<','
                 <<m.start<<','<<m.finish<<','<<det.issued<<','<<det.arrival<<','<<q.module<<','
                 <<q.start<<','<<q.finish<<','<<out.issued<<','<<out.arrival<<','<<op(out.operation).finish<<'\n';
        }
    }

    // First changed command for every drop, including a change in dispatch time.
    void compare(int site,const std::string& base,const Trial& x,const std::string& arm,const Trial& y,
                 int equal,const Probe& before,const Probe& after) {
        require(x.modules==y.modules,"placement changed");
        const auto& l=x.result.history;
        const auto& r=y.result.history;
        checkPrefix(l,r,equal);
        std::array<bool,65> seen{};
        for(size_t t=equal;t<std::max(l.pulses.size(),r.pulses.size());++t) {
            std::array<std::array<std::string,65>,2> command{};
            std::array<std::array<Point,65>,2> cell{};
            int side=0;
            for(auto run:{&l,&r}) {
                if(t<run->pulses.size()) for(auto m:run->pulses[t].moves) {
                    cell[side][m.droplet]=m.to;
                    if(!seen.at(m.droplet)) command[side][m.droplet]=
                        std::to_string(m.to.x)+"/"+std::to_string(m.to.y);
                }
                ++side;
            }
            for(int i=1;i<=64;++i) if(command[0][i]!=command[1][i]) {
                int oldInNew=-1,newInOld=-1;
                std::string againstNew,againstOld;
                if(!command[0][i].empty() && !command[1][i].empty() &&
                   before.grids.count(int(t+1)) && after.grids.count(int(t+1))) {
                    auto& oldGrid=before.grids.at(int(t+1));
                    auto& newGrid=after.grids.at(int(t+1));
                    require(oldGrid.now.at(i)==newGrid.now.at(i),"different origins before first change");
                    oldInNew=newGrid.status(i,cell[0][i]);
                    newInOld=oldGrid.status(i,cell[1][i]);
                    againstNew=newGrid.conflicts(i,cell[0][i],r.pulses[t]);
                    againstOld=oldGrid.conflicts(i,cell[1][i],l.pulses[t]);
                }
                diffs<<site<<','<<base<<','<<arm<<','<<i<<','<<t+1<<','<<command[0][i]<<','<<command[1][i]
                     <<','<<oldInNew<<','<<newInOld<<','<<againstNew<<','<<againstOld<<'\n';
                seen[i]=true;
            }
        }
    }
};

void replay(const Case& c,int site,bool extreme,int missed,Files& files) {
    Probe a{{'A'}},p{{'C'}};
    Trial base(c,'B',{},{},nullptr,{},a.hook()),full(c,'B',{},{},nullptr,{},p.hook());
    files.save(site,"A",base,a);
    files.save(site,"C",full,p);
    require(base.modules==full.modules,"initial placement");
    if(extreme) {
        std::vector<Action> effective;
        for(auto act:p.actions) if(act.changed) effective.push_back(act);
        require(!effective.empty(),"extreme pair with no intervention");
        std::string prev="A";
        std::unique_ptr<Trial> saved;
        Probe previous=std::move(a);
        for(size_t k=0;k<effective.size();++k) {
            bool last=k+1==effective.size();
            auto tag=last?std::string("C"):"P"+std::to_string(k+1);
            std::unique_ptr<Trial> current;
            Probe partial{{'C'},effective[k].end};
            if(!last) {
                current=std::make_unique<Trial>(c,'B',swap_trials::StepObserver{},swap_trials::StepObserver{},
                    nullptr,preview_audit::Options{},partial.hook());
                checkPrefix(full.result.history,current->result.history,partial.cutoff);
                files.save(site,tag,*current,partial);
            }
            files.compare(site,prev,saved?*saved:base,tag,last?full:*current,effective[k].first-1,
                          previous,last?p:partial);
            previous=std::move(partial);
            saved=std::move(current);
            prev=tag;
        }
    }
    if(!missed) return;
    Probe e{{'E'}};
    Trial original(c,'B',{},{},nullptr,{},e.hook());
    require(base.modules==original.modules,"E initial placement");
    files.save(site,"E",original,e);
    for(bool open:{false,true}) {
        Probe test{{'E'},500,missed,open};
        Trial changed(c,'B',{},{},nullptr,{},test.hook());
        require(test.occupiedBy>0,"interruption not reached");
        auto tag=open?"REOPEN":"CANCEL";
        files.save(site,tag,changed,test);
        files.compare(site,"E",original,tag,changed,missed-1,e,test);
    }
}

void run(const Path& root) {
    auto batch=inputs(41000);
    wave_trials::checkInputs(root.parent_path()/"adaptive_results",batch);
    delay_pilot::timelineEnabled=true;
    std::ifstream in(root/"sites.txt");
    Files files(root);
    int site,extreme,missed,count=0;
    while(in>>site>>extreme>>missed) {
        replay(batch.at(site),site,extreme!=0,missed,files);
        ++count;
    }
    require(in.eof() && count==318,"site count");
    for(auto f:{&files.runs,&files.actions,&files.tasks,&files.diffs})
        require(bool(f->flush()),"write error");
    std::cout<<"Replayed "<<count<<" distinct inputs\n";
}
}
