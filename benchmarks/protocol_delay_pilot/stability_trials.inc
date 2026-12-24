namespace stability_trials {
using order_trials::Trial;
using order_trials::Event;
using preview_audit::Case;
using preview_audit::Path;
constexpr int shards=8, samples=128;

struct Wire {
    int jobs=0;
    std::vector<Event> events;
    std::vector<std::string> draws;

    explicit Wire(std::istream& file,const Case& c) {
        std::string line,name,level;
        require(bool(std::getline(file,line)),"missing wire");
        std::replace(line.begin(),line.end(),',',' ');
        std::replace(line.begin(),line.end(),'/',' ');
        std::istringstream in(line);
        int seed=0,count=0;
        in>>name>>level>>seed>>jobs>>count;
        require(in && name==c.input.name && level==c.level && jobs==c.input.count && count>=0,
                "wire does not match original batch");
        for(int i=1;i<=count;++i) {
            int index=0;
            Event e{};
            in>>index>>e.step>>e.first>>e.second;
            require(in && index==i && e.step<=20 && std::max(e.first,e.second)<=2*jobs,"invalid conflict");
            events.push_back(e);
        }
        std::string outcomes;
        while(in>>outcomes) {
            require(outcomes.size()==size_t(jobs) && outcomes.find_first_not_of("OW")==std::string::npos,
                    "invalid outcome string");
            draws.push_back(outcomes);
        }
        require(draws.size()==samples,"missing outcome strings");
    }
};

void writeScene(std::ostream& out,const Case& c,const Trial& ref,int index,const Event& e) {
    out<<c.input.name<<','<<c.level<<','<<index<<',';
    const auto& moves=ref.result.history.pulses.at(e.step-1).moves;
    for(const auto& m:moves) {
        const auto& task=ref.result.log.routes.at(m.droplet);
        require(task.issued<=e.step,"unissued task");
        if(&m!=&moves.front()) out<<' ';
        out<<m.droplet<<'/'<<m.from.x<<'/'<<m.from.y<<'/'<<task.target.x<<'/'<<task.target.y;
    }
    out<<'\n';
}

void replay(std::ostream& out,std::ostream& scenes,Case c,const Wire& wire,int shard,
            const std::set<int>* trace=nullptr) {
    order_trials::Probe scan;
    const Trial ref(c,'B',scan.hook(),scan.original());
    int cutoff=501;
    for(int d=2*wire.jobs+1;d<=3*wire.jobs;++d) {
        const int t=order_trials::arrival(ref.result.log,d);
        if(t>0) cutoff=std::min(cutoff,t);
    }
    std::vector<Event> selected;
    for(const auto& e:scan.choices) {
        if(e.step>=cutoff || e.step>20 || std::max(e.first,e.second)>2*wire.jobs) continue;
        const auto& locked=wire.events.at(selected.size());
        require(locked.step==e.step && locked.first==e.first && locked.second==e.second,
                "different original conflict");
        selected.push_back(e);
        if(!trace && !shard) writeScene(scenes,c,ref,int(selected.size()),e);
    }
    require(selected.size()==wire.events.size(),"missing original conflict");
    for(int draw=shard;draw<samples;draw+=shards) {
        if(trace && draw%16 && trace->empty()) continue;
        c.input.outcomes=wire.draws.at(draw);
        const Trial base(c,'B');
        if(!selected.empty()) checkPrefix(ref.result.history,base.result.history,selected.back().step);
        if(trace) {
            c.input.variant=std::to_string(draw);
            order_trials::archive(out,c,0,base);
        } else out<<c.input.name<<','<<c.level<<','<<draw<<','<<base.result.log.finish<<',';
        int index=0;
        for(const auto& e:selected) {
            ++index;
            if(trace && draw%16 && !trace->count(index)) continue;
            order_trials::Probe change;
            change.target=&e;
            const Trial alt(c,'B',change.hook(),change.original());
            require(change.swaps==1 && base.modules==alt.modules,"failed single intervention");
            conflict_trials::checkChange(base.result.history,alt.result.history,e);
            if(trace) order_trials::archive(out,c,index,alt);
            else out<<(index==1?"":" ")<<alt.result.log.finish;
        }
        if(!trace) out<<'\n';
    }
}

void run(const Path& root,int shard,bool tracing=false) {
    require(shard>=0 && shard<shards,"use shard 0 through 7");
    const auto batch=swap_inputs::batch("look");
    wave_trials::checkInputs(root.parent_path()/"lookahead_results"/"look",batch);
    std::ifstream manifest((tracing?root.parent_path()/"stability_results":root)/"inputs.csv");
    std::map<std::pair<std::string,std::string>,std::set<int>> targets;
    if(tracing) {
        std::ifstream in(root/"selected.txt");
        std::string name,level;
        int i=0,count=0;
        while(in>>name>>level>>i) {
            require(targets[{name,level}].insert(i).second,"duplicate trace");
            ++count;
        }
        require(in.eof() && count==93,"incomplete trace list");
    }
    std::string line;
    std::getline(manifest,line);
    std::ofstream out(root/((tracing?"paths_":"runs_")+std::to_string(shard)+".csv")),scenes;
    out<<(tracing?"layout,variant,level,method,index,finish,routes\n":"layout,level,draw,base,swaps\n");
    if(!shard && !tracing) {
        scenes.open(root/"scenes.csv");
        scenes<<"layout,level,index,positions\n";
    }
    delay_pilot::timelineEnabled=true;
    int done=0;
    for(const auto& c:batch) if(c.input.variant=="draw0") {
        const Wire wire(manifest,c);
        replay(out,scenes,c,wire,shard,tracing?&targets[{c.input.name,c.level}]:nullptr);
        out.flush();
        if(!shard && !tracing) scenes.flush();
        require(out.good() && (tracing || shard || scenes.good()),"output write error");
        if(++done%8==0) std::cout<<"shard "<<shard<<" "<<done<<"/64"<<std::endl;
    }
    require(done==64 && !std::getline(manifest,line),"unexpected manifest size");
    delay_pilot::timelineEnabled=false;
}
} // namespace stability_trials
