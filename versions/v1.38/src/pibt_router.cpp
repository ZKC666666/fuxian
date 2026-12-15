#include "dmf/router.hpp"

#include <algorithm>
#include <stdexcept>

namespace dmf {

bool Router::canPlanPibt() const {
    if (!upcoming_blockages_.empty() || !evacuation_targets_.empty() || parked_yield_) return false;
    std::set<int> targets;
    for (const auto& [droplet, task] : tasks_) {
        (void)droplet;
        if (!targets.insert(index(task.target)).second) return false;
    }
    return true;
}

void Router::planPibt(const Occupancy& occupied, RouteDecisionTrace* trace) {
    used_pibt_ = true;
    std::vector<DropletId> order;
    order.reserve(tasks_.size());
    for (const auto& [droplet, task] : tasks_) {
        (void)task;
        if (std::any_of(pending_.begin(), pending_.end(), [&](const MoveCommand& move) {
                return move.droplet == droplet;
            })) continue;
        order.push_back(droplet);
    }
    std::sort(order.begin(), order.end(), [&](DropletId left, DropletId right) {
        return std::pair{pibt_task_start_.at(left), left} < std::pair{pibt_task_start_.at(right), right};
    });

    std::vector<PibtAgent> agents;
    agents.reserve(order.size());
    for (const auto droplet : order) {
        const auto current = positions_.at(droplet);
        const auto target = tasks_.at(droplet).target;
        const auto& field = fieldFor(target, 0);
        const bool watched = trace && trace->droplet == droplet;
        if (watched) {
            trace->from = current;
            trace->target = target;
            trace->action = "pibt";
            trace->layout_version = field_snapshot_->version;
            trace->field_version = field_versions_.at({index(target), 0});
        }
        auto& candidates = agents.emplace_back(PibtAgent{droplet, current, {}}).candidates;
        const auto consider = [&](Point next) {
            if (const auto* reason = positionRejection(next, droplet, occupied)) {
                if (watched) trace->candidates.push_back({next, reason});
                return;
            }
            const auto cell = index(next);
            const auto present = occupied.current[cell];
            // This dependency is available only if the physical rule allows entry into an occupied cell.
            candidates.push_back({next, present == droplet ? 0 : present});
            if (watched) trace->candidates.push_back({next, {}, field[cell]});
        };
        for (const auto next : neighbors(current)) consider(next);
        consider(current);
        std::stable_sort(candidates.begin(), candidates.end(), [&](PibtCandidate left, PibtCandidate right) {
            return field[index(left.destination)] < field[index(right.destination)];
        });
    }

    const auto assigned = assignPibtStep(agents, geometry_);
    pibt_stats_ = assigned.stats;
    if (!assigned.complete) throw std::logic_error("PIBT could not assign a safe waiting or movement step");
    for (std::size_t i = 0; i < agents.size(); ++i) {
        const auto& agent = agents[i];
        pending_.push_back({agent.droplet, agent.current, assigned.destinations[i]});
        if (trace && trace->droplet == agent.droplet) trace->chosen = assigned.destinations[i];
    }
}

}  // namespace dmf
