namespace yield_survey {
using namespace impact_trials;
using decision_trials::moveOf;
using blockage::cell;
using Ranks=std::map<int,std::map<int,int>>;

std::string source(const Input& in,int i,char leg) {
    return in.review ? flow::siteName(leg=='a'?"dispense_a":"dispense_b",i) : paper::sourceName(i,leg);
}

// Regroup only the b inputs. Every occupied boundary electrode stays in place.
Input paired(Input in,int level) {
    const int pairs=in.count/2;
    const int exchange=level==2 ? pairs : level==1 ? pairs/2 : 0;
    for (int i=0;i<in.count;++i) {
        auto b=in.ports.at(source(in,i,'a'));
        if (i%4<2) b.y+=2;
        else b.x+=2;
        in.ports.at(source(in,i,'b'))=b;
    }
    for (int i=0;i<exchange;++i)
        std::swap(in.ports.at(source(in,2*i,'b')),in.ports.at(source(in,2*i+1,'b')));
    return in;
}

std::vector<Input> fresh(int n,int first) {
    std::vector<Input> batch;
    for (auto in:priority_trials::unseen(n,first)) {
        if (in.variant!="draw0") continue;
        const int index=std::stoi(in.name.substr(in.name.rfind('_')+1));
        std::mt19937 random(6100000+100*n+index);
        std::bernoulli_distribution normal(in.review?0.9:0.7);
        std::set<std::string> draws;
        while (draws.size()<2) {
            in.outcomes.clear();
            for (int i=0;i<n;++i) in.outcomes+=normal(random)?(in.review?'P':'O'):(in.review?'F':'W');
            in.variant="draw"+std::to_string(draws.size());
            if (draws.insert(in.outcomes).second) batch.push_back(in);
        }
    }
    require(batch.size()==16,"missing independent layout");
    return batch;
}

struct Output {
    std::ofstream manifest,runs,events,follow,board;
    int serial=0,event=0;
    explicit Output(const std::filesystem::path& folder,bool exportBoard=true)
        : manifest(folder/"inputs.csv"),runs(folder/"runs.csv"),events(folder/"grants.csv"),
          follow(folder/"follow.csv") {
        manifest<<"level,layout,variant,n,outcomes,ports\n";
        runs<<"run,level,layout,variant,method,finish,early_commands,early_wait,commands,waits,edges\n";
        events<<"event,run,step,depth,root,a,b,wanted,from_a,to_a,from_b,to_b,suggested,rank_a,rank_b,next_move_a\n";
        follow<<"event,step,a,b,rank_a,rank_b\n";
        if (exportBoard) {
            board.open(folder/"snapshot.csv");
            require(board.good(),"snapshot output failed");
            board<<"id,x,y,current,previous,goal,blocked,restricted,cost\n";
        }
    }
    void check() {
        for (auto* f:{&manifest,&runs,&events,&follow,&board}) {
            if (f==&board && !board.is_open()) continue;
            f->flush();
            require(f->good(),"incomplete survey output");
        }
    }
};

// Frozen two-agent diagnostic only. Export the common geometry and each
// agent's reserved-area mask before planning at the archived cycle.
void snapshot(Output& out,const Router& router) {
    const auto& pos=StallObserver::positions(router);
    const auto& old=StallObserver::previous(router);
    const auto& live=StallObserver::liveTasks(router);
    require(live.size()==2 && pos.size()==2,"unexpected frozen snapshot");
    for (int id:{3,4}) {
        for (int y=49;y<=55;++y) for (int x=25;x<=31;++x) {
            const Point p{x,y};
            const int restriction=StallObserver::restrictedBy(router,id,p);
            out.board<<id<<','<<x<<','<<y<<','<<cell(pos.at(id))<<','<<cell(old.at(id))<<','
                     <<cell(live.at(id).target)<<','<<(restriction==-1)<<','<<restriction<<','
                     <<StallObserver::candidateCost(router,id,p)<<'\n';
        }
    }
}

int rankOf(const Ranks& ranks,int step,int id) {
    auto f=ranks.find(step);
    if (f==ranks.end() || !f->second.count(id)) return -1;
    return f->second.at(id);
}

void track(const Run& history,const Ranks& ranks,int t,const PriorityTransfer& e,Output& out) {
    const auto* a=moveOf(history,t,e.requester);
    const auto* b=moveOf(history,t,e.receiver);
    require(a && b,"missing participant");
    const int ra=rankOf(ranks,t,e.requester),rb=rankOf(ranks,t,e.receiver);
    int next=0;
    for (int k=t+1;k<=int(history.pulses.size());++k) {
        const auto* cmd=moveOf(history,k,e.requester);
        if (!cmd) break;
        if (!(cmd->from==cmd->to)) { next=k; break; }
    }
    out.events<<++out.event<<','<<out.serial<<','<<t<<','<<e.depth<<','<<e.root<<','
              <<e.requester<<','<<e.receiver<<','<<cell(e.wanted)<<','<<cell(a->from)<<','
              <<cell(a->to)<<','<<cell(b->from)<<','<<cell(b->to)<<','<<cell(e.proposed)<<','
              <<ra<<','<<rb<<','<<next<<'\n';
    if (e.depth!=1 || !(a->from==a->to) || !(b->to==e.proposed) || b->from==b->to ||
        !decision_trials::close(b->to,e.wanted)) return;
    require(ra>=0 && ra<rb,"invalid first-level grant");
    for (int k=t+1;k<=int(history.pulses.size());++k) {
        const auto* x=moveOf(history,k,e.requester);
        const auto* y=moveOf(history,k,e.receiver);
        if (!x || !y) break;
        out.follow<<out.event<<','<<k<<','<<cell(x->to)<<','<<cell(y->to)<<','
                  <<rankOf(ranks,k,e.requester)<<','<<rankOf(ranks,k,e.receiver)<<'\n';
        if (!(a->from==x->to) || !decision_trials::close(y->to,e.wanted) || y->to==b->from) break;
    }
}

void compareInput(const Input& in,const std::string& level,Output& out) {
    const auto prefix=level+","+in.name+","+in.variant+",";
    out.manifest<<prefix<<in.count<<','<<in.outcomes<<',';
    for (const auto& [name,p]:in.ports)
        out.manifest<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<cell(p);
    out.manifest<<'\n';
    for (const auto& method:task_priority_trials::methods) {
        if (method.mode==task_priority::Mode::Known || method.mode==task_priority::Mode::Chain) continue;
        task_priority::Trial trial{method.mode};
        Ranks ranks;
        trial.observe=[&](int step,const auto& order,const Router& router) {
            auto& frame=ranks[step];
            for (int i=0;i<int(order.size());++i) frame.emplace(order[i],i);
            if (step==495 && method.mode==task_priority::Mode::Prior &&
                in.name=="new25_7" && in.variant=="draw1") snapshot(out,router);
        };
        Files none;
        inheritance_trials::Events transfers;
        auto result=measure(in,hybrid_trials::arms.back(),{},none,nullptr,nullptr,
                            nullptr,nullptr,nullptr,&transfers,&trial);
        int early=0,earlyWait=0,commands=0,waits=0;
        int tick=0;
        for (const auto& p:result.history.pulses) {
            ++tick;
            for (const auto& m:p.moves) {
                ++commands;
                waits+=m.from==m.to;
                if (tick<=20) { ++early; earlyWait+=m.from==m.to; }
            }
        }
        out.runs<<++out.serial<<','<<prefix<<method.name<<','<<result.log.finish<<','<<early<<','
                <<earlyWait<<','<<commands<<','<<waits<<','<<transfers.size()<<'\n';
        for (const auto& [step,e]:transfers) track(result.history,ranks,step,e,out);
    }
}

void run(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    Output out(folder);
    delay_pilot::timelineEnabled=true;
    for (int first:{0,8,16,24}) for (int n:{9,12,15,25}) {
        if (first<16) {
            for (const auto& in:priority_trials::unseen(n,first)) compareInput(in,"old",out);
        } else {
            for (const auto& in:fresh(n,first))
                for (int level:{0,1,2}) compareInput(paired(in,level),std::to_string(level),out);
        }
        out.check();
        std::cout<<"first="<<first<<" n="<<n<<" runs="<<out.serial<<std::endl;
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace yield_survey
