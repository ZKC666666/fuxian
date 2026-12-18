#pragma once
#include "stall_observer.hpp"
#include <ostream>

namespace blockage {
using namespace dmf;
inline std::string cell(Point p) {
    return std::to_string(p.x)+"/"+std::to_string(p.y);
}

struct Snapshots {
    std::ostream& trace;
    std::ostream& options;
    std::ostream& maps;
};

struct Probe {
    std::string name;
    Snapshots* output=nullptr;
    YieldOrder order=YieldOrder::LowerFirst;
    int switchStep=12;
    int restoreStep=13;
    int last=0;
    int samePair=0,blockedSteps=0;
    int pairedTicks=0,coveredTicks=0,crossRequests=0;
    std::array<int,2> firstPair{};
    std::array<int,2> previousPair{};

    void before(Router& r,int step) const {
        if (!output) return;
        if (step==switchStep) StallObserver::diagnosticOrder(r,order);
        if (step==restoreStep) StallObserver::diagnosticOrder(r,YieldOrder::LowerFirst);
    }

    static std::string blockers(const Router& r,const DropletPositions& positions,
                                int id,Point q,bool history) {
        std::string result;
        for (const auto& [other,p]:positions) {
            if (other==id) continue;
            auto old=StallObserver::previous(r).find(other);
            auto pos=history && old!=StallObserver::previous(r).end()?old->second:p;
            if (std::max(std::abs(q.x-pos.x),std::abs(q.y-pos.y))<2)
                result+=(result.empty()?"":" ")+std::to_string(other);
        }
        return result;
    }

    void record(const Router& r,const DropletPositions& positions,int step) {
        if (last==step || (output && step<9)) return;
        if (last+1!=step) previousPair={};
        last=step;
        const auto pair=StallObserver::orderedPair(r);
        const auto& tasks=StallObserver::liveTasks(r);
        if (!output) {
            crossRequests+=r.crossStepLast().pair_requests;
            const bool ordered=r.usedPibtLastStep() && pair[0] && tasks.count(pair[0]) && tasks.count(pair[1]);
            const bool covered=ordered && std::max(
                std::abs(tasks.at(pair[0]).target.x-positions.at(pair[1]).x),
                std::abs(tasks.at(pair[0]).target.y-positions.at(pair[1]).y))<2;
            samePair=ordered ? (previousPair==pair?samePair+1:1) : 0;
            if (ordered && pairedTicks++==0) firstPair=pair;
            if (covered) ++coveredTicks;
            blockedSteps=covered ? (previousPair==pair?blockedSteps+1:1) : 0;
            previousPair=pair;
            return;
        }
        auto& [trace,options,maps]=*output;
        for (int id:{22,27}) {
            if (!tasks.count(id)) continue;
            const auto p=positions.at(id), target=tasks.at(id).target;
            const auto prefix=name+","+std::to_string(step)+","+std::to_string(id)+",";
            trace << prefix << cell(p) << ',' << cell(target) << ',' << pair[0] << ',' << pair[1]
                  << ',' << r.usedPibtLastStep() << ',' << StallObserver::stationary(r,id)
                  << ',' << r.detourSearches() << ',' << tasks.size() << ','
                  << blockers(r,positions,id,target,false) << ',' << blockers(r,positions,id,target,true) << '\n';
            if (!r.usedPibtLastStep() || (step>25 && step!=200 && step!=500)) continue;
            for (Point q:{p,Point{p.x-1,p.y},Point{p.x+1,p.y},Point{p.x,p.y-1},Point{p.x,p.y+1}}) {
                if (q.x<0 || q.y<0 || q.x>=60 || q.y>=60) continue;
                options << prefix << cell(q) << ',' << StallObserver::fieldCost(r,id,q) << ','
                        << StallObserver::restrictedBy(r,id,q) << ',' << blockers(r,positions,id,q,false)
                        << ',' << blockers(r,positions,id,q,true) << '\n';
            }
            if (step!=12 && step!=25 && step!=200) continue;
            for (int y=0;y<60;++y) for (int x=0;x<60;++x) {
                Point q{x,y};
                const auto region=StallObserver::restrictedBy(r,id,q);
                const auto current=blockers(r,positions,id,q,false);
                const auto history=blockers(r,positions,id,q,true);
                if (region || !current.empty() || !history.empty())
                    maps << prefix << cell(q) << ',' << region << ',' << current << ',' << history << '\n';
            }
        }
    }
};
} // namespace blockage
