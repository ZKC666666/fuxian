#pragma once

#include "dmf/router.hpp"

namespace delay_pilot {
inline thread_local bool timelineEnabled = false;
inline thread_local bool allowOwners = false;
inline thread_local int limitHits = 0;
inline thread_local long long routingNs = -1;

inline bool ownReservation(const std::vector<dmf::UpcomingBlockage>& reservations,
                           const dmf::DropletPositions& positions,
                           const std::map<dmf::DropletId, dmf::RoutingTask>& tasks,
                           const std::deque<std::array<dmf::MoveCommand, 2>>& plan) {
    if (reservations.size() != 1 || positions.size() != 2) return false;
    const auto& region = reservations.front();
    if (region.inputs.size() != 2 || tasks.empty()) return false;
    const auto operation = tasks.begin()->second.operation;
    for (const auto id : region.inputs) {
        if (!positions.count(id)) return false;
        const auto task = tasks.find(id);
        if (task == tasks.end()) {
            if (plan.empty()) return false;
            const auto& step = plan.front();
            const auto& move = step[0].droplet == id ? step[0] : step[1];
            if (move.droplet != id || !(move.from == move.to) || !(positions.at(id) == move.to))
                return false;
        } else if (task->second.module_id != region.module.id || task->second.operation != operation) {
            return false;
        }
    }
    return true;
}

struct Timing {
    long long total = 0, peak = 0;
    int decisions = 0, over = 0;
    void record(long long ns) {
        ++decisions;
        total += ns;
        if (ns > peak) peak = ns;
        if (ns > 250000) ++over;
    }
};
}  // namespace delay_pilot
