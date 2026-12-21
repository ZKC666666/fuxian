namespace decision_trials {
using namespace impact_trials;
using inheritance_trials::Events;
using decision_probe::Replay;

struct Choice {
    int step,id;
    std::string kind;
    std::set<int> participants;
    bool executed;
};

const MoveCommand* moveOf(const Run& run,int step,int id) {
    if (step<1 || step>static_cast<int>(run.pulses.size())) return nullptr;
    const auto& moves=run.pulses[step-1].moves;
    for (const auto& m:moves) if (m.droplet==id) return &m;
    return nullptr;
}

std::vector<Choice> choices(const Run& run,const std::vector<decision_probe::Search>& searches,
                            const Events& transfers) {
    std::vector<Choice> list;
    for (const auto& s:searches) {
        const auto* m=moveOf(run,s.step,s.id);
        require(m!=nullptr,"BFS without command");
        list.push_back({s.step,s.id,s.early?"early":"fallback",{s.id},
                        s.length>0 && m->to==s.first && !(m->to==m->from)});
    }
    std::map<std::pair<int,int>,size_t> groups;
    for (const auto& [step,t]:transfers) {
        const auto [it,first]=groups.emplace(std::make_pair(step,t.root),list.size());
        if (first) list.push_back({step,t.root,"yield",{t.root},false});
        auto& group=list.at(it->second);
        group.participants.insert(t.receiver);
        const auto* m=moveOf(run,step,t.receiver);
        require(m!=nullptr,"transfer without command");
        if (m->to==t.proposed && !(m->to==t.baseline) && !(m->from==m->to)) group.executed=true;
    }
    return list;
}

struct Output {
    Files logs;
    std::ofstream manifest,decisions,live,evidence;
    explicit Output(const std::filesystem::path& folder)
        : logs(folder),manifest(folder/"inputs.csv"),decisions(folder/"choices.csv"),
          live(folder/"live.csv"),evidence(folder/"blocking.csv") {
        manifest<<"layout,variant,n,outcomes,ports\n";
        decisions<<"base,alternative,kind,step,actor,participants,executed,hits,changed\n";
        live<<"base,step,id\n";
        evidence<<"alternative,other,actor,step,from,target,previous,current,planned\n";
    }
    void input(const Input& in) {
        manifest<<in.name<<','<<in.variant<<','<<in.count<<','<<in.outcomes<<',';
        for (const auto& [name,p]:in.ports)
            manifest<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(p);
        manifest<<'\n';
    }
    void check() {
        for (auto f:{&logs.runs,&logs.ops,&logs.routes,&manifest,&decisions,&live,&evidence}) {
            f->flush();
            require(f->good(),"incomplete decision impact report");
        }
    }
};

bool close(Point a,Point b) {
    return std::abs(a.x-b.x)<2 && std::abs(a.y-b.y)<2;
}

// Conservative witness: same other droplet, same start cell at the same tick.
// In the alternative it moves; in the reference it waits and an involved
// droplet's recorded position forbids that exact move. Save one witness per pair.
void witness(Output& out,const Measurement& base,const Measurement& alt,const Choice& choice,int other) {
    const auto& original=base.log.routes.at(other);
    const auto& counter=alt.log.routes.at(other);
    require(original.issued==counter.issued && original.operation==counter.operation &&
            original.target==counter.target,"unaligned active transport");
    const int end=std::min(original.arrival,counter.arrival ? counter.arrival:500);
    for (int t=choice.step;t<=end;++t) {
        const auto* a=moveOf(base.history,t,other);
        const auto* b=moveOf(alt.history,t,other);
        if (!a || !b || !(a->from==b->from) || !(a->from==a->to) || b->from==b->to) continue;
        for (int id:choice.participants) {
            const auto* p=moveOf(base.history,t,id);
            if (!p) continue;
            const auto* last=moveOf(base.history,t-1,id);
            const auto past=last ? last->from : p->from;
            if (!close(past,b->to) && !close(p->from,b->to) && !close(p->to,b->to)) continue;
            using blockage::cell;
            out.evidence<<out.logs.serial<<','<<other<<','<<id<<','<<t<<','<<cell(a->from)<<','
                        <<cell(b->to)<<','<<cell(past)<<','<<cell(p->from)<<','<<cell(p->to)<<'\n';
            return;
        }
    }
}

void replay(const Input& in,Output& out,const Measurement& base,int reference,const Choice& choice) {
    int alternative=0,hits=0;
    bool changed=false;
    if (choice.executed) {
        Replay replay;
        replay.omitAt=choice.step;
        replay.drop=choice.id;
        replay.transfer=choice.kind=="yield";
        decision_probe::Scope scope(replay);
        Events events;
        const auto alt=measure(in,hybrid_trials::arms.back(),{},out.logs,nullptr,nullptr,
                               nullptr,nullptr,nullptr,&events);
        alternative=out.logs.serial;
        hits=replay.hits;
        require(hits==1,"not exactly one omitted decision");
        checkPrefix(base.history,alt.history,choice.step-1);
        const auto& ref=base.history.pulses.at(choice.step-1).moves;
        require(ref.size()==alt.history.pulses.at(choice.step-1).moves.size(),"active set changed");
        for (const auto& m:ref) {
            const auto* other=moveOf(alt.history,choice.step,m.droplet);
            require(other && m.from==other->from,"initial positions changed");
            if (!(m.to==other->to)) changed=true;
            if (!choice.participants.count(m.droplet)) witness(out,base,alt,choice,m.droplet);
        }
    }
    out.decisions<<reference<<','<<alternative<<','<<choice.kind<<','<<choice.step<<','<<choice.id<<',';
    for (int id:choice.participants) out.decisions<<(id==*choice.participants.begin()?"":" ")<<id;
    out.decisions<<','<<choice.executed<<','<<hits<<','<<changed<<'\n';
}

void sample(const Input& in,Output& out) {
    out.input(in);
    std::vector<decision_probe::Search> searches;
    Events transfers;
    Replay capture;
    capture.searches=&searches;
    Measurement base;
    {
        decision_probe::Scope scope(capture);
        base=measure(in,hybrid_trials::arms.back(),{},out.logs,nullptr,nullptr,
                     nullptr,nullptr,nullptr,&transfers);
    }
    const int ref=out.logs.serial;
    require(base.log.finish>0 && base.searches==static_cast<int>(searches.size()),"reference changed");
    std::set<int> steps;
    for (const auto& c:choices(base.history,searches,transfers)) {
        if (c.executed && steps.insert(c.step).second)
            for (auto m:base.history.pulses.at(c.step-1).moves)
                out.live<<ref<<','<<c.step<<','<<m.droplet<<'\n';
        replay(in,out,base,ref,c);
    }
}

void run(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    Output out(folder);
    delay_pilot::timelineEnabled=true;
    for (int batch:{0,8}) for (int n:{9,12,15,25}) {
        for (const auto& in:priority_trials::unseen(n,batch)) sample(in,out);
        out.check();
        std::cout<<"first layout="<<batch<<" groups="<<n<<" runs="<<out.logs.serial<<std::endl;
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace decision_trials
