#pragma once
#include "priority_score.hpp"
#include "conflict_hook.hpp"
#include <tuple>

namespace task_priority {
using namespace dmf;
enum class Mode { Base, Distance, Stage, Fixed, Prior, Known, Chain, Wait, Slack };

// The review protocol assigns new numeric ids in completion order. Match the
// producing operation and its output slot instead of reusing those numbers.
using Identity=std::tuple<std::string,std::string,int>;
inline Identity identity(int id,const impact::Timeline& log,const DynamicDag& dag) {
    const auto& op=dag.operation(log.producers.at(id));
    auto it=std::find(op.outputs.begin(),op.outputs.end(),id);
    if (it==op.outputs.end()) throw std::logic_error("missing producer output");
    return {dag.blockName(op.block_instance),op.spec_id,static_cast<int>(it-op.outputs.begin())};
}

struct Baseline {
    std::map<Identity,int> ids;
    std::set<int> critical;
    void trace(const impact::Timeline& log,const DynamicDag& dag) {
        if (log.finish<1 || !ids.empty()) throw std::logic_error("invalid baseline");
        std::map<int,std::vector<int>> inputs;
        for (const auto& [id,route]:log.routes) {
            if (!ids.emplace(identity(id,log,dag),id).second)
                throw std::logic_error("ambiguous producer identity");
            inputs[route.operation].push_back(id);
        }
        std::vector<int> pending;
        for (const auto& [id,op]:log.operations) if (op.finish==log.finish) pending.push_back(id);
        std::set<int> seen;
        while (!pending.empty()) {
            const int id=pending.back();
            pending.pop_back();
            if (!seen.insert(id).second) continue;
            const auto& op=log.operations.at(id);
            for (int g:op.gates)
                if (log.operations.at(g).finish+1==op.ready) pending.push_back(g);
            for (int d:inputs[id]) {
                const auto& r=log.routes.at(d);
                if (r.arrival!=op.lastArrival || (!op.gates.empty() && !r.moved)) continue;
                critical.insert(d);
                pending.push_back(log.producers.at(d));
            }
        }
    }
};

struct Trial {
    Mode mode;
    const std::string* known=nullptr;
    const Baseline* chain=nullptr;
    Baseline* record=nullptr;
    int step=0,calls=0,changed=0;
    std::vector<int> first;
    std::ostream* trace=nullptr;
    std::function<void(int,std::vector<int>&,const Router&)> adjust;
    std::function<void(int,const std::vector<int>&,const Router&)> observe;
    const std::vector<int>* baseSlack=nullptr;

    conflict::OrderHook bind(bool review,int edge,const Router& router,const DropletPositions& pos,
                             const DynamicDag& dag,const UpperLayer& upper,const impact::Timeline& log) {
        if ((baseSlack!=nullptr)!=(mode==Mode::Slack) ||
            (known!=nullptr)!=(mode==Mode::Known) || (chain!=nullptr)!=(mode==Mode::Chain) ||
            (record && mode!=Mode::Base)) throw std::logic_error("invalid information boundary");
        return [&,this,review,edge](std::vector<int>& order) {
            ++calls;
            if (order.size()>1 && mode!=Mode::Base) {
                const auto& tasks=StallObserver::liveTasks(router);
                const auto original=order;
                std::map<int,long long> score;
                if (mode==Mode::Wait) {
                    for (int d:order) {
                        const auto it=log.routes.find(d);
                        score[d]=it==log.routes.end()?0:it->second.idle;
                    }
                } else if (mode==Mode::Slack) {
                    for (int d:order) score[d]=-baseSlack->at(d);
                } else if (mode==Mode::Chain) {
                    for (int d:order) {
                        const int baseId=chain->ids.at(identity(d,log,dag));
                        score[d]=chain->critical.count(baseId);
                    }
                } else if (mode==Mode::Distance || mode==Mode::Stage) {
                    for (int d:order) {
                        const auto& task=tasks.at(d);
                        int cost=priority_check::distance(pos.at(d),task.target);
                        if (mode==Mode::Stage) {
                            const auto type=dag.operationType(task.operation);
                            cost+=upper.durationFor(task.operation);
                            if (!review && type==OperationType::Mix) cost+=1+2;
                            if (review && type==OperationType::Detect) cost+=1+29;
                            if (review && type==OperationType::Waste) cost+=2+8+1+29;
                        }
                        score[d]=cost;
                    }
                } else {
                    const auto scores=priority_check::estimate(step,review,edge,tasks,pos,dag,upper,log,known);
                    for (int d:order) {
                        const auto& s=scores.at(d);
                        // Quantize ties to maintain a strict weak ordering for stable_sort.
                        score[d]=std::llround((mode==Mode::Fixed ? s.fixed:s.risk)*1e10);
                    }
                }
                std::stable_sort(order.begin(),order.end(),[&](int a,int b){return score.at(a)>score.at(b);});
                if (order!=original) ++changed;
                if (trace) {
                    for (size_t rank=0;rank<order.size();++rank) {
                        const int d=order[rank];
                        const auto p=pos.at(d);
                        const auto goal=tasks.at(d).target;
                        *trace<<step<<','<<rank<<','<<d<<','<<p.x<<','<<p.y<<','<<goal.x<<','<<goal.y
                              <<','<<score.at(d)<<'\n';
                    }
                }
            }
            if (calls==1) first=order;
            if (adjust) adjust(step,order,router);
            if (observe) observe(step,order,router);
        };
    }
};
} // namespace task_priority
