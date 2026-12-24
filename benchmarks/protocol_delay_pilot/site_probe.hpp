#pragma once
#include "dmf/placement.hpp"
#include "dmf/routing_task.hpp"
#include "dmf/upper_layer.hpp"
#include <chrono>
#include <functional>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <tuple>

namespace site_probe {
using namespace dmf;
using Clock=std::chrono::steady_clock;
inline long long elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
}

struct Timing {
    using WaveChoice=std::function<std::pair<int,int>(const std::vector<RoutingTask>&,
        const DropletPositions&,const std::vector<UpcomingBlockage>&)>;
    WaveChoice firstPair;
    long long choiceNs=0;
    std::vector<long long> cycles,placement;
    std::vector<long long>* routingSamples=nullptr;
    std::vector<int> firstWave;
    const DropletPositions* previous=nullptr;
    const std::map<int,RoutingTask>* live=nullptr;
    const DynamicDag* currentDag=nullptr; // Only during the simulation loop.
    int tick=0;
    Timing() {
        cycles.reserve(500);
        placement.reserve(500);
    }
};
inline thread_local Timing* timer=nullptr;

struct Decision {
    int operation;
    std::string name;
    std::vector<Point> sources;
    std::vector<int> drops;
    int original;
    std::vector<int> available;
    std::vector<VirtualModule> shortlist;

    auto score(const VirtualModule& module) const {
        const auto p=module.center();
        const Point a=sources.at(0), b=sources.at(1);
        const int left=std::abs(a.x-p.x+1)+std::abs(a.y-p.y);
        const int right=std::abs(b.x-p.x-1)+std::abs(b.y-p.y);
        const int dx=2*p.x-a.x-b.x,dy=2*p.y-a.y-b.y;
        return std::make_tuple(std::max(left,right),dx*dx+dy*dy,module.id);
    }
};

struct Probe {
    std::function<VirtualModule(const Decision&,const DropletPositions&,
        const std::vector<RoutingTask>&,const std::vector<VirtualModule>&)> online;
    std::vector<VirtualModule> eligible;
    std::vector<Decision> decisions;
    const std::vector<Decision>* reference=nullptr;
    size_t next=0,target=0;
    int replacement=0;
    bool applied=false;

    void choose(int op,const std::string& name,const std::vector<Point>& positions,
                const std::vector<int>& drops,VirtualModule& chosen,const DropletPositions& all,
                const std::vector<RoutingTask>& tasks,const UpperLayer& upper) {
        if (applied) return;
        if (online && drops.size()!=2) return;
        Decision d{op,name,positions,drops,chosen.id};
        if (!online) for (const auto& m:eligible) d.available.push_back(m.id);
        if (reference) {
            const auto& old=reference->at(next);
            if (op!=old.operation || name!=old.name || positions!=old.sources || drops!=old.drops ||
                chosen.id!=old.original || d.available!=old.available)
                throw std::logic_error("placement history diverged");
            if (next++!=target) return;
            auto it=std::find_if(eligible.begin(),eligible.end(),[&](const auto& m){return m.id==replacement;});
            if (it==eligible.end() || replacement==chosen.id || drops.size()!=2)
                throw std::logic_error("invalid alternative");
            chosen=*it;
            applied=true;
            return;
        }
        if (drops.size()==2) {
            d.shortlist.push_back(chosen);
            std::sort(eligible.begin(),eligible.end(),[&](const auto& a,const auto& b){
                return d.score(a)<d.score(b);
            });
            for (const auto& m:eligible) {
                if (m.id!=chosen.id) d.shortlist.push_back(m);
                if (d.shortlist.size()==4) break;
            }
        }
        if (online) chosen=online(d,all,tasks,upper.activeBlockages());
        else decisions.push_back(std::move(d));
    }
};

inline thread_local Probe* active=nullptr;
struct Scope {
    explicit Scope(Probe& p) {
        if (active) throw std::logic_error("nested placement replay");
        active=&p;
    }
    ~Scope(){active=nullptr;}
    Scope(const Scope&)=delete;
    Scope& operator=(const Scope&)=delete;
};
} // namespace site_probe
