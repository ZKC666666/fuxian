// Observer only. Wait diagnostics use the actual command snapshot. Alarm flags
// use the destinations just selected, with the current cost maps held fixed.
namespace long_wait_trials {
using preview_audit::Path;
using preview_audit::Case;
using order_trials::Trial;
using namespace horizon_model;

bool close(Point p,Point q) {
    return std::max(std::abs(p.x-q.x),std::abs(p.y-q.y))<2;
}

struct Drop {
    int id;
    Point old,now,next,goal;
    const std::vector<int>* cost=nullptr;
    int region=0,still=0;
};

struct Choices {
    int downhill=0,free=0,history=0,planned=0,legal=0;
    int blocker=0;
    bool fixed=false,queue=false,stopped=false,mutual=false;
};

struct Recorder {
    std::array<int,65> still{};
    std::array<std::vector<int>,65> tokens;
    std::vector<Drop> frame;

    Choices examine(const Router& r,const Drop& a,bool forecast) const {
        const Point p=forecast?a.next:a.now;
        const auto& costs=*a.cost;
        const auto& regions=StallObserver::regions(r);
        const auto& blocked=StallObserver::obstacles(r);
        Choices c;
        for(Point shift:std::array<Point,4>{{{1,0},{0,1},{-1,0},{0,-1}}}) {
            const Point q{p.x+shift.x,p.y+shift.y};
            if(!inside(q)) continue;
            const int k=cell(q);
            if(blocked[k] || costs[k]==infinity ||
               (a.region!=-1 && regions[k] && regions[k]!=a.region)) continue;
            const bool down=costs[k]<costs[cell(p)];
            c.downhill+=down;
            bool open=true,history=true,planned=true;
            for(const auto& b:frame) if(b.id!=a.id) {
                const Point other=forecast?b.next:b.now;
                if(close(q,other)) {
                    open=false;
                    if(down) {
                        if(!c.blocker) c.blocker=b.id;
                        else if(c.blocker!=b.id) c.blocker=-1;
                        c.fixed|=!b.cost || other==b.goal;
                        c.queue|=b.cost && b.goal==a.goal;
                        c.stopped|=b.still>=2;
                        if(b.cost) {
                            const int targetDelta=priority_check::distance(other,a.goal)-priority_check::distance(p,a.goal);
                            const int peerDelta=priority_check::distance(p,b.goal)-priority_check::distance(other,b.goal);
                            c.mutual|=targetDelta<0 && peerDelta<0;
                        }
                    }
                }
                if(close(q,forecast?b.now:b.old)) history=false;
                if(!forecast && close(q,b.next)) planned=false;
            }
            c.free+=down && open;
            c.history+=down && open && history;
            c.planned+=down && open && history && planned;
            c.legal+=open && history && planned;
        }
        return c;
    }

    int flags(const Router& r,const Drop& a) const {
        const auto c=examine(r,a,true);
        int neighbors=0;
        for(const auto& b:frame) if(b.id!=a.id && std::abs(a.next.x-b.next.x)<=3 &&
                                  std::abs(a.next.y-b.next.y)<=3) ++neighbors;
        int bits=0;
        const bool tests[]={c.downhill && !c.free, !c.history, c.legal<=1, c.legal==0, c.fixed,
            c.queue, c.stopped, c.mutual, c.blocker<0, neighbors>=2, neighbors>=4,
            priority_check::distance(a.next,a.goal)<=4, c.downhill==1, c.downhill==0,
            a.cost->at(cell(a.next))>=a.cost->at(cell(a.now))};
        for(bool test:tests) bits=2*bits+test;
        return bits;
    }

    int diagnostic(const Router& r,const Drop& a) const {
        const auto c=examine(r,a,false);
        // 1 no descent, 2 other present, 3 previous positions, 4 simultaneous plans, 5 other.
        const int reason=!c.downhill?1:!c.free?2:!c.history?3:!c.planned?4:5;
        const int state=c.fixed+2*c.queue+4*c.stopped+8*c.mutual;
        return -(reason*1000000 + c.legal*100000 + state*1000
                 + (StallObserver::searchResult(r,a.id)+1)*100+c.blocker+1);
    }

    void snapshot(const Router& r,const std::vector<PibtAgent>& agents,const PibtAssignment& assignment) {
            const auto& previous=StallObserver::previous(r);
            std::array<int,65> order{};
            for(size_t i=0;i<agents.size();++i) order.at(agents[i].droplet)=int(i+1);
            frame.clear();
            for(const auto& [id,p]:StallObserver::positions(r)) {
                auto old=previous.find(id);
                auto& b=frame.emplace_back(Drop{id,old==previous.end()?p:old->second,p,p,p});
                if(order.at(id)) {
                    require(agents[order[id]-1].current==p,"position mismatch");
                    b.next=assignment.destinations.at(order[id]-1);
                    b.goal=StallObserver::liveTasks(r).at(id).target;
                    b.region=StallObserver::allowedRegion(r,id);
                    b.cost=&StallObserver::distances(r,id);
                } else {
                    for(const auto& m:StallObserver::planned(r)) if(m.droplet==id) b.next=m.to;
                }
                b.still=still.at(id);
            }
    }

    cycle_probe::Hook observe() {
        return [this](const Router& r,const auto& agents,const auto& assignment) {
            snapshot(r,agents,assignment);
            for(const auto& b:frame) if(b.cost) {
                const bool wait=b.next==b.now;
                tokens[b.id].push_back(wait?diagnostic(r,b):flags(r,b));
                still[b.id]=wait?b.still+1:0;
            }
        };
    }
};

void capture(std::ostream& out,std::ostream& detail,Case& c,int d) {
    Recorder recorder;
    wait_probe::Trace attempts;
    wait_probe::Observe observe(attempts);
    decision_probe::Replay replay;
    std::vector<std::array<int,3>> clears;
    std::vector<decision_probe::Search> searches;
    replay.cleared=&clears;
    replay.searches=&searches;
    decision_probe::Scope monitor(replay);
    const Trial trial(c,'B',{},{},nullptr,{},recorder.observe());
    const auto& log=trial.result.log;
    require(log.finish>0,"uncompleted run");
    const int n=c.input.count;
    const auto prefix=c.input.name+","+c.level+","+std::to_string(d)+",";
    for(auto v:clears)
        detail<<prefix<<v[1]<<','<<v[0]<<",reset,"<<v[2]<<'\n';
    for(auto v:attempts.checks)
        detail<<prefix<<v.id<<','<<v.step<<','<<(v.open?"open":"closed")<<','<<v.wait<<'\n';
    for(auto v:searches)
        detail<<prefix<<v.id<<','<<v.step<<",search,"<<v.length<<'\n';
    for(int id=1;id<=4*n;++id) {
        const auto& route=log.routes.at(id);
        const auto& tokens=recorder.tokens.at(id);
        require(int(tokens.size())==route.moved+route.idle,"unobserved command");
        require(std::count_if(tokens.begin(),tokens.end(),[](int x){return x<0;})==route.idle,
                "idle count mismatch");
        out<<c.input.name<<','<<c.level<<','<<d<<','<<c.input.outcomes<<','<<log.finish<<','
           <<id<<','<<route.issued<<','<<route.arrival<<',';
        site_preview::series(out,tokens);
        out<<'\n';
    }
}

// Retrospective diagnosis only. Pick a known long stop and preserve just its
// counter for a fixed window. No other drop or earlier command can change.
void isolate(std::ostream& out,Case& c,int draw) {
    const Trial ref(c,'B');
    const auto& history=ref.result.history;
    std::array<int,65> consecutive{};
    for(size_t i=0;i<history.pulses.size();++i) {
        for(const auto& m:history.pulses[i].moves) {
            const int id=m.droplet;
            auto& length=consecutive.at(id);
            length=m.from==m.to?length+1:0;
            if(length!=10) continue;
            const int onset=int(i)+1-9;
            wait_probe::Retention memory;
            memory.onlyDrop=id;
            for(int t=onset;t<onset+30;++t) memory.onlyTicks.insert(t);
            wait_probe::Scope keep(&memory);
            wait_probe::Trace trace;
            wait_probe::Observe observe(trace);
            decision_probe::Replay probe;
            std::vector<decision_probe::Search> searches;
            probe.searches=&searches;
            decision_probe::Scope record(probe);
            const Trial alt(c,'B');
            checkPrefix(history,alt.result.history,onset-1);
            int resume=0, firstSearch=0, firstPath=0;
            for(size_t j=onset-1;j<alt.result.history.pulses.size() && !resume;++j)
                for(const auto& q:alt.result.history.pulses[j].moves)
                    if(q.droplet==id && !(q.from==q.to)) resume=int(j)+1;
            for(auto s:searches) if(s.id==id && s.step>=onset && s.step<=resume) {
                if(!firstSearch) firstSearch=s.step;
                if(!firstPath && s.length) firstPath=s.step;
            }
            require(resume && alt.result.log.finish>0 && alt.modules==ref.modules,"invalid counter replay");
            out<<c.input.name<<','<<c.level<<','<<draw<<','<<id<<','<<onset<<','<<resume-onset
               <<','<<ref.result.log.finish<<','<<alt.result.log.finish<<','<<memory.saves
               <<','<<firstSearch<<','<<firstPath<<'\n';
        }
    }
}

void run(const Path& root,int shard,bool treatment=false) {
    require(shard>=0 && shard<4,"expected shard 0 through 3");
    std::filesystem::create_directories(root);
    delay_pilot::timelineEnabled=true;
    for(bool fresh:{false,true}) {
        const std::string group=fresh?"unseen26":"look";
        auto batch=swap_inputs::batch(group);
        wave_trials::checkInputs(root.parent_path()/(fresh?"mechanism_results":"lookahead_results")/group,batch);
        std::ifstream in(root.parent_path()/"stability_results"/"inputs.csv");
        std::string header;
        std::getline(in,header);
        std::ofstream out(root/(group+(treatment?"_counter_":"_")+std::to_string(shard)+".csv"));
        std::ofstream detail;
        if(treatment) out<<"layout,level,draw,drop,start,length_K,R,K,saves,search,path\n";
        else {
            detail.open(root/(group+"_detail_"+std::to_string(shard)+".csv"));
            detail<<"layout,level,draw,id,step,action,value\n";
            out<<"layout,level,draw,outcomes,finish,id,issued,arrival,tokens\n";
        }
        int wire=0;
        for(auto c:batch) if(c.input.variant=="draw0") {
            auto& x=c.input;
            if(fresh) {
                const int layout=std::stoi(x.name.substr(x.name.find('_')+1));
                std::mt19937 rng(927000000+x.count*100000+layout*2+(c.level=="random"));
                for(int d=0;d<32;++d) {
                    for(auto& tx:x.outcomes) tx=rng()<3006477107u?'O':'W';
                    if(wire%4==shard) {
                        if(treatment) isolate(out,c,d);
                        else capture(out,detail,c,d);
                    }
                }
            } else {
                const stability_trials::Wire w(in,c);
                if(wire%4==shard) for(int d=0;d<128;d+=16) {
                    x.outcomes=w.draws.at(d);
                    if(treatment) isolate(out,c,d);
                    else capture(out,detail,c,d);
                }
            }
            if(++wire%16==0) std::cout<<group<<" "<<wire<<std::endl;
        }
        out.flush();
        if(!treatment) detail.flush();
        require(wire==64 && out.good() && (treatment || detail.good()),"write failed");
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace long_wait_trials
