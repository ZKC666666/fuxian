#pragma once

#include "dmf/execution_loop.hpp"
#include "owner_probe.hpp"

#include <algorithm>
#include <ostream>
#include <stdexcept>
#include <string>

namespace delay_pilot {
struct ProtocolAudit {
    dmf::RoutingMode mode;
    std::string prefix;
    std::ostream* trace;
    int prefixEnd = 0;
    std::ostream* diagnostic = nullptr;
    int prefixCalls = 0;
    std::map<int, dmf::RoutingTask> tasks;
    Timing pibt;
    int reserved = 0, shared = 0, special = 0;
    int inheritance = 0, backtracks = 0, moved = 0, arrivals = 0;
    int lastMove = 0, lastArrival = 0, pibtThroughLastMove = 0;

    void observe(const dmf::StepReport& report, const dmf::Router& router) {
        for (const auto& task : report.routing_tasks) tasks.emplace(task.droplet, task);
        const bool used = routingNs >= 0 && router.usedPibtLastStep();
        std::string_view source = "idle";
        if (used) {
            source = "pibt";
            pibt.record(routingNs);
            inheritance += router.pibtLastStep().inheritances;
            backtracks += router.pibtLastStep().backtracks;
        } else if (routingNs >= 0) {
            source = "cost";
            if (report.step <= prefixEnd) {
                ++prefixCalls;
            } else if (mode != dmf::RoutingMode::CostField) {
                switch (router.lastPibtGate()) {
                    case dmf::PibtGate::Reserved: ++reserved; source = "reserved"; break;
                    case dmf::PibtGate::SharedTarget: ++shared; source = "shared"; break;
                    case dmf::PibtGate::Special: ++special; source = "special"; break;
                    default: throw std::logic_error("unclassified fallback");
                }
            }
        }
        for (std::size_t i = 0; i < report.moves.size(); ++i) {
            const auto& move = report.moves[i];
            const auto actual = report.observed.at(i).observed;
            if (!(move.from == actual)) {
                ++moved;
                lastMove = report.step;
                pibtThroughLastMove = pibt.decisions;
            }
            if (!trace) continue;
            const auto task = tasks.find(move.droplet);
            const auto goal = task == tasks.end() ? dmf::Point{-1,-1} : task->second.target;
            *trace << prefix << ',' << report.step << ',' << source << ',' << move.droplet
                   << ',' << move.from.x << ',' << move.from.y << ',' << move.to.x << ',' << move.to.y
                   << ',' << actual.x << ',' << actual.y << ',' << goal.x << ',' << goal.y
                   << ',' << (task == tasks.end() ? -1 : task->second.module_id) << '\n';
        }
        for (const auto& arrival : report.route_arrivals) {
            if (!tasks.erase(arrival.droplet)) throw std::logic_error("unknown arrival");
            ++arrivals;
            lastArrival = report.step;
        }
    }
};
}  // namespace delay_pilot
