namespace bottleneck_trials {
using namespace impact_trials;

// Capture actual positions immediately before placement. All movement and
// completion feedback comes later within the same tick in ExecutionLoop.
struct Replay {
    Files log;
    std::ofstream inputs, snapshots, counts, waitsLog;
    explicit Replay(const std::filesystem::path& folder)
        : log(folder), inputs(folder/"inputs.csv"), snapshots(folder/"positions.csv"),
          counts(folder/"counts.csv"), waitsLog(folder/"waits.csv") {
        waitsLog<<"run,step,drop,x,y,reason,blockers,common,active\n";
        log.onWait=[this](const Router& router,int step,int id,StallObserver::Wait reason) {
            const auto p=StallObserver::positions(router).at(id);
            waitsLog<<log.serial+1<<','<<step<<','<<id<<','<<p.x<<','<<p.y<<','<<int(reason);
            StallObserver::Evidence evidence;
            if (reason==StallObserver::Wait::Current || reason==StallObserver::Wait::Queue)
                evidence=StallObserver::inspect(router,id);
            std::set<int> live;
            for (auto d:evidence.required)
                if (StallObserver::liveTasks(router).count(d)) live.insert(d);
            for (const auto* ids:{&evidence.blockers,&evidence.required,&live}) {
                waitsLog<<',';
                task_priority_trials::series(waitsLog,*ids);
            }
            waitsLog<<'\n';
        };
        inputs<<"level,layout,variant,n,outcomes,ports\n";
        snapshots<<"run,step,positions\n";
        counts<<"run,commands,waits,early_commands,early_wait,edges,pibt_commands,pibt_waits,searches\n";
    }

    void measureInput(const Input& in,const std::string& level) {
        inputs<<level<<','<<in.name<<','<<in.variant<<','<<in.count<<','<<in.outcomes<<',';
        for (const auto& [name,p]:in.ports)
            inputs<<(name==in.ports.begin()->first?"":" ")<<name<<'='<<blockage::cell(p);
        inputs<<'\n';
        task_priority::Trial ranking{task_priority::Mode::Base};
        std::set<std::pair<int,int>> ranked;
        ranking.observe=[&](int t,const auto& order,const Router&) {
            for (int id:order) ranked.emplace(t,id);
        };
        inheritance_trials::Events transfers;
        auto result=measure(in,hybrid_trials::arms.back(),{},log,nullptr,nullptr,
                            nullptr,nullptr,nullptr,&transfers,&ranking);
        require(result.log.finish>0,"D timed out");
        std::set<int> ticks;
        for (const auto& [id,r]:result.log.routes) ticks.insert(r.issued);
        for (int t:ticks) {
            require(t>=2,"no pre-placement snapshot");
            const auto& before=result.history.pulses.at(t-2).positions;
            snapshots<<log.serial<<','<<t<<',';
            for (const auto& [id,p]:before)
                snapshots<<(id==before.begin()->first?"":" ")<<id<<'='<<blockage::cell(p);
            snapshots<<'\n';
        }
        int step=0,commands=0,waits=0,early=0,earlyWait=0,pibt=0,pibtWait=0;
        for (const auto& pulse:result.history.pulses) {
            ++step;
            for (const auto& m:pulse.moves) {
                const bool idle=m.from==m.to;
                ++commands;
                waits+=idle;
                if (step<=20) { ++early; earlyWait+=idle; }
                if (ranked.count({step,m.droplet})) { ++pibt; pibtWait+=idle; }
            }
        }
        require(pibt==int(ranked.size()),"missing PIBT commands");
        counts<<log.serial<<','<<commands<<','<<waits<<','<<early<<','<<earlyWait<<','
              <<transfers.size()<<','<<pibt<<','<<pibtWait<<','<<result.searches<<'\n';
    }
    void check() {
        for (auto* file:{&log.ops,&log.runs,&log.routes,&inputs,&snapshots,&counts,&waitsLog}) {
            file->flush();
            require(file->good(),"incomplete bottleneck data");
        }
    }
};

void run(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    Replay replay(folder);
    delay_pilot::timelineEnabled=true;
    for (int first:{0,8,16,24}) for (int n:{9,12,15,25}) {
        if (first<16) {
            for (const auto& in:priority_trials::unseen(n,first)) replay.measureInput(in,"old");
        } else {
            for (const auto& in:yield_survey::fresh(n,first))
                for (int level:{0,1,2}) replay.measureInput(yield_survey::paired(in,level),std::to_string(level));
        }
        replay.check();
        std::cout<<"runs="<<replay.log.serial<<std::endl;
    }
    require(replay.log.serial==512,"incomplete D replay");
    delay_pilot::timelineEnabled=false;
}
} // namespace bottleneck_trials
