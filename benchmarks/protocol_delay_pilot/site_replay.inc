namespace site_replay {
using namespace impact_trials;
using site_probe::Decision;
using site_probe::Probe;

Measurement simulate(const Input& in,Probe& probe) {
    site_probe::Scope scope(probe);
    Files none;
    task_priority::Trial ranking{task_priority::Mode::Base};
    inheritance_trials::Events transfers;
    return measure(in,hybrid_trials::arms.back(),{},none,nullptr,nullptr,
                   nullptr,nullptr,nullptr,&transfers,&ranking);
}

// Include routes issued earlier in this tick. Never compare newly generated
// droplet IDs after a change in the completion order.
std::vector<int> peers(const Timeline& base,const std::vector<Decision>& decisions,size_t index) {
    const int t=base.operations.at(decisions[index].operation).placed;
    std::set<int> earlier;
    for (size_t i=0;i<index;++i) earlier.insert(decisions[i].operation);
    std::vector<int> result;
    for (const auto& [id,r]:base.routes) {
        if (r.arrival && r.arrival<t) continue;
        if (r.issued<t || (r.issued==t && earlier.count(r.operation))) result.push_back(id);
    }
    return result;
}

struct Output {
    std::ofstream inputs,options;
    explicit Output(const std::filesystem::path& dir)
        :inputs(dir/"inputs.csv"),options(dir/"options.csv") {
        inputs<<"level,layout,variant,n,outcomes,ports,base,commands,waits\n";
        options<<"level,layout,variant,op,task,wave,tick,eligible,rank,module,slow,center2,"
                 "arrived,finish,own_wait,peer_count,peer_wait,peer_arrival,late_peers,all_wait,commands\n";
    }
    void check(){
        inputs.flush(); options.flush();
        require(inputs.good() && options.good(),"failed replay logs");
    }
};

std::pair<int,int> totals(const Timeline& log) {
    int commands=0,waits=0;
    for (const auto& [id,r]:log.routes) {
        commands+=r.moved+r.idle;
        waits+=r.idle;
    }
    return {commands,waits};
}

void record(std::ostream& out,const std::string& prefix,const Decision& d,int rank,
            const Timeline& log,const Timeline& base,const std::vector<int>& others) {
    const auto& op=log.operations.at(d.operation);
    const auto& module=d.shortlist.at(rank);
    require(op.module==module.id && op.placed==base.operations.at(d.operation).placed,
            "wrong placement applied");
    int peerWait=0,peerArrival=0,late=0;
    for (int id:others) {
        const auto& r=log.routes.at(id);
        const auto& original=base.routes.at(id);
        require(r.operation==original.operation && r.issued==original.issued && r.target==original.target,
                "changed an existing route");
        peerWait+=r.idle;
        peerArrival+=r.arrival;
        late+=r.arrival>original.arrival;
    }
    const int own=log.routes.at(d.drops[0]).idle+log.routes.at(d.drops[1]).idle;
    const auto [slow,center,id]=d.score(module);
    const auto [commands,waits]=totals(log);
    out<<prefix<<d.operation<<','<<d.name<<','<<(op.placed==3?"first":"later")<<','
       <<op.placed<<','<<d.available.size()<<','<<rank<<','<<id<<','<<slow<<','<<center<<','
       <<op.lastArrival<<','<<log.finish<<','<<own<<','<<others.size()<<','<<peerWait<<','
       <<peerArrival<<','<<late<<','<<waits<<','<<commands<<'\n';
}

void compare(const Input& in,const std::string& level,Output& out) {
    const auto prefix=level+","+in.name+","+in.variant+",";
    Probe baseline;
    const auto base=simulate(in,baseline);
    const auto [commands,waits]=totals(base.log);
    out.inputs<<prefix<<in.count<<','<<in.outcomes<<',';
    for (const auto& [name,p]:in.ports)
        out.inputs<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(p);
    out.inputs<<','<<base.log.finish<<','<<commands<<','<<waits<<'\n';

    const auto& decisions=baseline.decisions;
    int first=0;
    for (size_t i=0;i<decisions.size();++i) {
        const auto& d=decisions[i];
        if (d.drops.size()!=2) continue;
        const int tick=base.log.operations.at(d.operation).placed;
        first+=tick==3;
        const auto others=peers(base.log,decisions,i);
        record(out.options,prefix,d,0,base.log,base.log,others);
        for (size_t j=1;j<d.shortlist.size();++j) {
            Probe change;
            change.reference=&decisions;
            change.target=i;
            change.replacement=d.shortlist[j].id;
            try {
                const auto trial=simulate(in,change);
                require(change.applied,"missing forced choice");
                checkPrefix(base.history,trial.history,tick-1);
                record(out.options,prefix,d,static_cast<int>(j),trial.log,base.log,others);
            } catch (const std::exception& e) {
                std::cerr<<prefix<<d.operation<<','<<change.replacement<<" failed: "<<e.what()<<std::endl;
                throw;
            }
        }
    }
    require(first==in.count,"unexpected first-wave size");
    out.check();
}

void run(const std::filesystem::path& dir,int index) {
    require(index>=0 && index<40,"layout index out of range");
    std::filesystem::create_directories(dir);
    Output out(dir);
    delay_pilot::timelineEnabled=true;
    for (int n:{9,12,15,25}) {
        const int block=index/8*8;
        const auto batch=index<16 ? priority_trials::unseen(n,block) : yield_survey::fresh(n,block);
        for (const auto& in:batch) {
            if (in.name!="new"+std::to_string(n)+"_"+std::to_string(index)) continue;
            if (index<16) compare(in,"old",out);
            else for (int level=0;level<3;++level)
                compare(yield_survey::paired(in,level),std::to_string(level),out);
        }
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace site_replay
