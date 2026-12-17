#pragma once
#include "dmf/execution_loop.hpp"
#include "stall_observer.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace impact {
using namespace dmf;

struct OperationTimes {
    int ready = 0, placed = 0, lastArrival = 0, start = 0, finish = 0;
    int outputWait = 0, held = 0, module = 0, duration = 0;
    std::set<int> gates;
};

struct RouteTimes {
    int operation, drop, issued;
    Point target;
    int firstMove = 0, arrival = 0, moved = 0, idle = 0;
};

struct Timeline {
    std::map<int, OperationTimes> operations;
    std::map<int, RouteTimes> routes;
    std::map<int, int> producers;
    std::map<int, std::array<int,6>> reasons;
    int finish = -1, withheld = 0, heldTicks = 0;

    void record(const StepReport& report, const DynamicDag& dag, const UpperLayer& upper) {
        const int step = report.step;
        for (int id : report.ready_before_placement) {
            auto& op = operations[id];
            if (!op.ready) {
                op.ready = step;
                op.duration = upper.durationFor(id);
            }
            if (dag.operation(id).state == OperationState::Waiting) continue;
            op.placed = step;
            if (dag.operationType(id) == OperationType::Dispense) op.lastArrival = step;
        }
        for (const auto& task : report.routing_tasks) {
            operations.at(task.operation).module = task.module_id;
            if (!routes.emplace(task.droplet,RouteTimes{task.operation,task.droplet,step,task.target}).second)
                throw std::logic_error("droplet has more than one route");
        }
        for (size_t i=0; i<report.moves.size(); ++i) {
            const auto& move = report.moves[i];
            auto& route = routes.at(move.droplet);
            if (!route.firstMove && !(move.from==move.to)) route.firstMove = step;
            if (move.from == report.observed[i].observed) ++route.idle;
            else ++route.moved;
        }
        for (const auto& a : report.route_arrivals) {
            auto& route = routes.at(a.droplet);
            if (route.arrival || route.operation!=a.operation) throw std::logic_error("wrong route arrival");
            route.arrival = step;
            const auto& inputs = dag.operation(a.operation).inputs;
            if (std::all_of(inputs.begin(),inputs.end(),[&](int d){return routes.at(d).arrival>0;}))
                operations.at(a.operation).lastArrival = step;
        }
        for (int id : report.started) operations.at(id).start = step;
        for (int id : report.waiting_for_output_space) ++operations.at(id).outputWait;
        for (int id : report.completed) {
            auto& op = operations.at(id);
            op.finish = step;
            if (step != op.start + op.duration + op.outputWait)
                throw std::logic_error("duration mismatch");
            for (int d : dag.operation(id).outputs)
                if (!producers.emplace(d,id).second) throw std::logic_error("duplicate output");
        }
        for (auto& [id,op] : operations) {
            if (op.start || !op.lastArrival || !op.module) continue;
            const auto& held = report.held_modules;
            if (std::find(held.begin(),held.end(),op.module)!=held.end()) ++op.held;
        }
    }
};

// Delay the feedback for one route, starting at its first non-idle command.
// Keep the planned and observed motions separate. Natural holds still consume a tick.
struct Pause {
    int drop = 0, at = 0, length = 0;
    Point observe(const MoveCommand& move, int step, Timeline& trace) const {
        if (step<at || step>=at+length || move.droplet!=drop) return move.to;
        if (step==at && move.from==move.to) throw std::logic_error("first delayed command was idle");
        ++trace.heldTicks;
        if (!(move.from==move.to)) ++trace.withheld;
        return move.from;
    }
};
}  // namespace impact
