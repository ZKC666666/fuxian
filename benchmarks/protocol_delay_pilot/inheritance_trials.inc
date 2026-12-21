namespace inheritance_trials {
using namespace impact_trials;
using Events=std::vector<std::pair<int,PriorityTransfer>>;
constexpr std::array<YieldArm,3> methods{{
    {"basic",RoutingMode::ProtocolPibt},independent,{"inherit",RoutingMode::ProtocolInherit}
}};

struct Report {
    std::ofstream times,actions,events;
    explicit Report(const std::filesystem::path& dir)
        : times(dir/"runs.csv"),actions(dir/"bay_moves.csv"),events(dir/"events.csv") {
        times<<"layout,variant,n,method,round,finish,decisions,ns\n";
        actions<<"layout,method,step,id,from,planned,actual\n";
        events<<"layout,variant,step,root,depth,requester,receiver,wanted,from,baseline,proposed,planned,actual,entered\n";
    }
    void timing(const std::string& prefix,int round,int finish,const std::vector<long long>& ns) {
        times<<prefix<<','<<round<<','<<finish<<','<<ns.size()<<',';
        for (size_t i=0;i<ns.size();++i) times<<(i?" ":"")<<ns[i];
        times<<'\n';
    }
    void trace(const std::string& prefix,const Run& run,const Events& log,bool bay=false) {
        using blockage::cell;
        for (const auto& [step,t]:log) {
            const auto& pulse=run.pulses.at(step-1);
            const auto& moves=pulse.moves;
            const auto it=std::find_if(moves.begin(),moves.end(),[&](auto m){return m.droplet==t.receiver;});
            require(it!=moves.end(),"missing receiver");
            // Follow this request only until its first move, not a future visit to the same cell.
            int entered=0;
            for (size_t k=step-1;k<run.pulses.size();++k) {
                const auto& p=run.pulses[k];
                const auto move=std::find_if(p.moves.begin(),p.moves.end(),[&](auto m){return m.droplet==t.requester;});
                if (move==p.moves.end()) break;
                const auto actual=bay ? p.positions.at(t.requester) : move->to;
                if (move->from==actual) continue;
                if (actual==t.wanted) entered=static_cast<int>(k+1);
                break;
            }
            // No faults in the protocols. A bay failure is reflected by the feedback position.
            Point actual=it->to;
            if (bay) actual=pulse.positions.at(t.receiver);
            events<<prefix<<','<<step<<','<<t.root<<','<<t.depth<<','<<t.requester<<','<<t.receiver
                  <<','<<cell(t.wanted)<<','<<cell(it->from)<<','<<cell(t.baseline)<<','<<cell(t.proposed)
                  <<','<<cell(it->to)<<','<<cell(actual)<<','<<entered<<'\n';
        }
    }
    void check() {
        times.flush();actions.flush();events.flush();
        require(times.good() && actions.good() && events.good(),"incomplete output");
    }
};

enum class Bay { Two, Active, Fixed, Failure };
Run small(Bay bay,YieldArm arm,std::vector<long long>& times,Events& log) {
    const int row=bay==Bay::Active || bay==Bay::Fixed ? 3:2;
    DropletPositions positions{{1,{2,row}},{2,{4,row}}};
    if (row==3) positions.emplace(3,Point{4,1});
    auto previous=positions;
    Router router(7,row+1,positions,2,CostFieldMode::WaitForLatest,1,
                  PairRecoveryMode::OnRepetition,arm.mode);
    std::vector<VirtualModule> walls;
    for (int y=0;y<row;++y) for (int x=0;x<7;++x) {
        const bool open=row==2 ? x==4 : (y==1 && x>=4) || (y==2 && x==4);
        if (!open) walls.push_back({1+x+7*y,{x,y},1});
    }
    router.setBlockages(walls);
    std::vector<RoutingTask> tasks{{1,1,{6,row},0},{2,2,{0,row},0}};
    if (bay==Bay::Active) tasks.push_back({3,3,{4,3},0});
    router.addTasks(tasks);
    Run run;
    for (int step=1;step<=50 && router.hasTasks();++step) {
        const auto before=positions;
        StepReport pulse;
        const auto start=std::chrono::steady_clock::now();
        pulse.moves=router.planStep();
        times.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now()-start).count());
        for (const auto& t:router.transfersLastStep()) log.emplace_back(step,t);
        for (const auto& m:pulse.moves) {
            const bool fail=bay==Bay::Failure && step==1 && m.droplet==2;
            require(m.to.y<=row && std::none_of(walls.begin(),walls.end(),
                [&](const auto& wall){return wall.top_left==m.to;}),"move hits wall");
            pulse.observed.push_back({m.droplet,fail ? m.from:m.to});
        }
        auditMoves(before,previous,pulse,7);
        router.applyFeedback(pulse.observed);
        run.pulses.push_back({pulse.moves,positions,{},{}});
        previous=before;
        if (bay==Bay::Fixed) require(positions.at(3)==Point{4,1},"parked droplet moved");
        if (!router.hasTasks()) {
            for (const auto& task:tasks) require(positions.at(task.droplet)==task.target,"wrong endpoint");
            run.finish=step;
        }
    }
    return run;
}

// Agent 2 beats agent 3 to a contested area without inheritance. Agent 1 can
// lend its priority to 3. The move of 3 must now win over 2, not just be tried.
template<size_t N>
void competition(Report& out,const std::array<YieldArm,N>& arms) {
    for (auto arm:arms) {
        DropletPositions positions{{1,{2,3}},{2,{6,1}},{3,{4,3}}};
        Router r(7,4,positions,2,CostFieldMode::WaitForLatest,1,PairRecoveryMode::OnRepetition,arm.mode);
        r.addTasks({{1,1,{6,3},0},{2,2,{4,1},0},{3,3,{0,3},0}});
        StepReport pulse;
        pulse.moves=r.planStep();
        for (auto m:pulse.moves) pulse.observed.push_back({m.droplet,m.to});
        auditMoves(positions,positions,pulse,7);
        r.applyFeedback(pulse.observed);
        const bool inherit=arm.mode==RoutingMode::ProtocolInherit || arm.mode==RoutingMode::ProtocolHybrid;
        require((positions.at(3)==Point{4,2})==inherit && (positions.at(2)==Point{5,1})!=inherit,
                "receiver did not take requester's rank");
        for (auto m:pulse.moves)
            out.actions<<"competition,"<<arm.name<<",1,"<<m.droplet<<','<<blockage::cell(m.from)
                       <<','<<blockage::cell(m.to)<<','<<blockage::cell(positions.at(m.droplet))<<'\n';
    }
}

template<size_t N>
void runBays(Report& out,const std::array<YieldArm,N>& arms) {
    competition(out,arms);
    for (const auto& [bay,name]:std::map<Bay,std::string>{{Bay::Two,"two"},{Bay::Active,"chain"},
            {Bay::Fixed,"fixed"},{Bay::Failure,"failure"}}) {
        std::array<Run,N> refs;
        for (int round=0;round<=static_cast<int>(N);++round) for (size_t j=0;j<N;++j) {
            const auto index=(round+j)%N;
            const auto arm=arms[index];
            std::vector<long long> ns;
            Events events;
            const auto result=small(bay,arm,ns,events);
            if (round==0) { refs[index]=result; continue; }
            dependency_trials::match(refs[index],result);
            out.timing(name+",bay,0,"+arm.name,round,result.finish,ns);
            if (round!=1) continue;
            std::cout<<name<<" "<<arm.name<<" finish="<<result.finish<<" edges="<<events.size()<<std::endl;
            if (index==N-1) out.trace(name+",bay",result,events,true);
            if (arm.mode==RoutingMode::ProtocolInherit || arm.mode==RoutingMode::ProtocolHybrid) {
                if (bay==Bay::Fixed) require(events.empty() && result.finish<0,"unexpected fixed recovery");
                else require(result.finish>0 && !events.empty(),"missing active yield");
                if (bay==Bay::Active) require(events.front().second.depth==2,"missing chain");
                if (bay==Bay::Failure) require(result.pulses[0].positions.at(2)==Point{4,2} &&
                    result.pulses[1].positions.at(2)==Point{4,1},"failure was not retried");
            } else require(events.empty(),"transfer leaked to reference");
            int k=0;
            for (const auto& p:result.pulses) {
                ++k;
                for (const auto& m:p.moves)
                    out.actions<<name<<','<<arm.name<<','<<k<<','<<m.droplet<<','<<blockage::cell(m.from)
                               <<','<<blockage::cell(m.to)<<','<<blockage::cell(p.positions.at(m.droplet))<<'\n';
            }
        }
    }
    out.check();
}

void checks() {
    // Two simultaneous blockers or a shared terminal must not cause a grant.
    for (bool shared:{false,true}) {
        DropletPositions positions{{1,{2,2}},{2,{4,shared?2:1}}};
        if (!shared) positions.emplace(3,Point{4,3});
        Router r(9,6,positions,2,CostFieldMode::WaitForLatest,1,
                 PairRecoveryMode::OnRepetition,RoutingMode::ProtocolInherit);
        std::vector<RoutingTask> tasks{{1,1,{6,2},0},{2,2,shared?Point{6,2}:Point{2,1},0}};
        if (!shared) tasks.push_back({3,3,{2,3},0});
        r.addTasks(tasks);
        r.planStep();
        for (auto t:r.transfersLastStep()) require(t.root!=1,"invalid grant to a shared target or multiple owners");
    }
}

void compare(const Input& input,Report& out) {
    const auto prefix=input.name+","+input.variant;
    std::array<Run,3> reference;
    for (int round=0;round<=3;++round) for (size_t j=0;j<3;++j) {
        const auto index=(j+round)%3;
        const auto& arm=methods[index];
        conflict::Trial timer{conflict::Mode::Baseline};
        Files none;
        Events events;
        auto run=measure(input,arm,{},none,nullptr,nullptr,&timer,nullptr,nullptr,&events);
        if (!round) {
            reference[index]=std::move(run.history);
            continue;
        }
        dependency_trials::match(reference[index],run.history);
        if (index!=2) require(events.empty(),"inheritance in control run");
        out.timing(prefix+","+std::to_string(input.count)+","+arm.name,round,run.log.finish,timer.times);
        if (round==1) out.trace(prefix,run.history,events);
    }
}

// Independent of timer runs. Save the complete board at the timeout boundary.
void audit(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    std::ofstream out(folder/"limit_states.csv"),manifest(folder/"audit.csv");
    std::ofstream paths(folder/"frozen_paths.csv");
    paths<<"run,drop,length,path\n";
    out<<"run,step,id,x,y,old_x,old_y,next_x,next_y,gx,gy,wait,cost,right,down,left,up\n";
    manifest<<"run,layout,variant,finish\n";
    int serial=0;
    delay_pilot::timelineEnabled=true;
    for (int n:{9,12,15,25}) {
        for (const auto& in:priority_trials::unseen(n)) {
            Files none;
            dependency::Snapshot snapshot{out,++serial};
            snapshot.firstStep=500;
            snapshot.paths=&paths;
            const auto run=measure(in,methods[2],{},none,nullptr,nullptr,nullptr,nullptr,&snapshot);
            manifest<<serial<<','<<in.name<<','<<in.variant<<','<<run.log.finish<<'\n';
        }
    }
    delay_pilot::timelineEnabled=false;
    out.flush();
    manifest.flush();
    paths.flush();
    require(out.good() && manifest.good() && paths.good() && serial==64,"incomplete audit");
}

void run(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    Report out(folder);
    checks();
    runBays(out,methods);
    delay_pilot::timelineEnabled=true;
    std::ofstream inputs(folder/"inputs.csv");
    inputs<<"layout,variant,n,outcomes,ports\n";
    for (int n:{9,12,15,25}) {
        for (const auto& in:priority_trials::unseen(n)) {
            inputs<<in.name<<','<<in.variant<<','<<in.count<<','<<in.outcomes<<',';
            for (const auto& [name,p]:in.ports)
                inputs<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(p);
            inputs<<'\n';
            compare(in,out);
        }
        out.check();
        std::cout<<"Protocol groups="<<n<<" verified"<<std::endl;
    }
    inputs.flush();
    require(inputs.good(),"incomplete inputs");
    delay_pilot::timelineEnabled=false;
}
} // namespace inheritance_trials
