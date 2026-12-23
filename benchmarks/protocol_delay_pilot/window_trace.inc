namespace preview_audit {
using window_policy::depth;
using preview_score::distance;

// Evaluate every depth on the same B state. Diagnostic output never feeds
// back into the policy that supplies the next state.
struct Paths {
    std::array<std::array<Point,2>,depth> positions;
    std::array<int,depth> loss{};

    Paths(const Scene& scene,Point p) {
        auto sim=scene.aimed(p);
        std::vector<int> initial;
        for (auto& b:sim.bodies) initial.push_back(distance(b.now,b.goal));
        for (int i=0;i<depth;++i) {
            sim.advance();
            for (size_t j=0;j<sim.bodies.size();++j) {
                const auto& b=sim.bodies[j];
                loss[i]+=distance(b.now,b.goal)-std::max(0,initial[j]-i-1);
            }
            positions[i]={sim.bodies[sim.bodies.size()-2].now,sim.bodies.back().now};
        }
    }
};

void record(const Case& c,std::ostream& out,const Decision& d,const Scene& scene,int tick,int base) {
    std::vector<Paths> trials;
    for (const auto& m:d.shortlist) trials.emplace_back(scene,m.center());
    int moved=0;
    out<<c.prefix('B')<<tick<<','<<d.operation<<','<<base<<','<<window_policy::margin(d)<<',';
    for (size_t j=0;j<trials.size();++j) {
        out<<(j?" ":"")<<d.shortlist[j].id<<'=';
        for (int i=0;i<depth;++i) {
            if (trials[j].positions[i]!=trials[0].positions[i] && (!moved || moved>i+1)) moved=i+1;
            out<<(i?"/":"")<<trials[j].loss[i];
        }
    }
    out<<','<<moved<<',';
    for (int i=0;i<depth;++i) {
        size_t choice=0;
        for (size_t j=1;j<trials.size();++j) {
            if (window_policy::rank(d,d.shortlist[j],trials[j].loss[i])<
                window_policy::rank(d,d.shortlist[choice],trials[choice].loss[i])) choice=j;
        }
        out<<(i?" ":"")<<d.shortlist[choice].id;
    }
    out<<'\n';
}

void windows(const Path& dir,const std::vector<Case>& batch) {
    std::ofstream out(dir/"windows.csv"), base(dir/"baseline.csv");
    out<<"layout,variant,level,method,tick,op,base,gap,losses,first_move_difference,selected\n";
    base<<"layout,variant,level,method,finish,commands,waits\n";
    int i=0;
    for (const auto& c:batch) {
        Timing t;
        Selector b{'B',c.input.side,c.input.review};
        auto policy=[&](const Decision& d,const auto& all,const auto& issued,const auto& blocks){
            auto m=b(d,all,issued,blocks);
            if (!b.review || d.name.find("check_")==0)
                record(c,out,d,preview_score::snapshot(b.side,d,all,issued,blocks,t),t.tick,m.id);
            return m;
        };
        const auto result=simulate(c.input,policy,t);
        const auto [commands,waits]=site_replay::totals(result.log);
        base<<c.prefix('B')<<result.log.finish<<','<<commands<<','<<waits<<'\n';
        if (++i%224==0) std::cout<<"windows "<<i<<std::endl;
    }
    require(i==896 && out.good() && base.good(),"incomplete window traces");
}

// Try each other shortlisted site for an unfinished first-wave operation.
// Replay decisions before it exactly; then resume the same online method.
void replacements(const Path& dir,const std::vector<Case>& batch) {
    std::ofstream out(dir/"swaps.csv");
    out<<"layout,variant,level,method,op,original,replacement,finish\n";
    for (const auto& c:batch) {
        const auto& in=c.input;
        const char method=in.count==25?'B':'C';
        Selector policy{method,in.side,in.review};
        Timing clock;
        std::map<int,Decision> first;
        auto observe=[&](const Decision& d,const auto& all,const auto& tasks,const auto& blocks) {
            if (clock.tick==3) first.emplace(d.operation,d);
            return policy(d,all,tasks,blocks);
        };
        const auto base=simulate(in,observe,clock);
        require(base.log.finish==-1,"timeout not reproduced");
        std::set<int> unfinished;
        for (const auto& [id,r]:base.log.routes) if (!r.arrival) unfinished.insert(r.operation);
        for (int op:unfinished) {
            const auto& d=first.at(op);
            const auto original=base.log.operations.at(op).module;
            for (auto m:d.shortlist) {
                if (m.id==original) continue;
                Timing t;
                bool applied=false;
                auto replace=[&](const Decision& live,const auto& all,const auto& tasks,const auto& blocks) {
                    auto chosen=policy(live,all,tasks,blocks);
                    if (applied) return chosen;
                    require(base.log.operations.at(live.operation).module==chosen.id,"earlier site changed");
                    if (live.operation!=op) return chosen;
                    require(t.tick==3 && d.sources==live.sources && d.drops==live.drops &&
                            std::any_of(live.shortlist.begin(),live.shortlist.end(),
                                        [&](const auto& option){return option.id==m.id;}),"invalid swap");
                    applied=true;
                    return m;
                };
                const auto trial=simulate(in,replace,t);
                require(applied && trial.log.operations.at(op).module==m.id,"missing swap");
                checkPrefix(base.history,trial.history,2);
                out<<c.prefix(method)<<op<<','<<original<<','<<m.id<<','<<trial.log.finish<<'\n';
            }
        }
    }
    require(out.good(),"replacement log failed");
}
} // namespace preview_audit
