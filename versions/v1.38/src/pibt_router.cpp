#include "dmf/router.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace dmf {

bool Router::usesDetours() const {
    return routing_mode_ == RoutingMode::ProtocolSolo || routing_mode_ == RoutingMode::ProtocolHybrid;
}

bool Router::usesInheritance() const {
    return routing_mode_ == RoutingMode::ProtocolInherit || routing_mode_ == RoutingMode::ProtocolHybrid;
}

bool Router::protocolPibt() const {
    return routing_mode_ == RoutingMode::ProtocolPibt || routing_mode_ == RoutingMode::ProtocolCross ||
           usesDetours() || usesInheritance();
}

// All downhill alternatives must be blocked by an actual idle droplet.
// A previous position or a reservation alone cannot trigger this shortcut.
bool Router::blockedByInactive(DropletId id, Point target, int region, const Occupancy& occupied) const {
    const auto& cost = fields_.at({index(target),region});
    const auto current = positions_.at(id);
    if (cost[index(current)] == std::numeric_limits<int>::max()) return false;
    bool downhill = false;
    for (Point q : neighbors(current)) {
        if (!contains(q) || blocked_[index(q)] || upcomingBlocks(q,region) ||
            cost[index(q)] >= cost[index(current)]) continue;
        downhill = true;
        bool inactive = false;
        // ProtocolHybrid is restricted to a separation of two, as is the chain planner.
        for (int y=std::max(0,q.y-1); y<=std::min(height_-1,q.y+1) && !inactive; ++y) {
            for (int x=std::max(0,q.x-1); x<=std::min(width_-1,q.x+1); ++x) {
                const auto other=occupied.current[index({x,y})];
                if (other && !tasks_.count(other)) { inactive=true; break; }
            }
        }
        if (!inactive) return false;
    }
    return downhill;
}

int Router::reservedFor(DropletId id) const {
    const auto owner = upcoming_input_owners_.find(id);
    return owner == upcoming_input_owners_.end() ? 0 : owner->second;
}

PibtGate Router::pibtGate() const {
    if (!evacuation_targets_.empty() || !waiting_for_evacuation_.empty() ||
        !crossing_modules_.empty() || parked_yield_) return PibtGate::Special;
    if (protocolPibt()) return PibtGate::Eligible;
    if (!upcoming_blockages_.empty()) return PibtGate::Reserved;
    std::set<int> targets;
    for (const auto& [droplet, task] : tasks_) {
        (void)droplet;
        if (!targets.insert(index(task.target)).second) return PibtGate::SharedTarget;
    }
    return PibtGate::Eligible;
}

// A path proves reachability only for this snapshot. Reuse it if the leader
// can still join the path and all remaining cells are still safe.
bool Router::canLead(DropletId id, const Occupancy& occupied) {
    const auto here = positions_.at(id);
    const auto goal = tasks_.at(id).target;
    const int module = reservedFor(id);
    if (!yield_path_.empty() && yield_path_.front() == goal) {
        if (yield_path_.back() == here) yield_path_.pop_back();
        const auto valid = [&](Point q) {
            return legal(q, id, occupied) && !upcomingBlocks(q, module);
        };
        if (!yield_path_.empty()) {
            const auto next = yield_path_.back();
            if (std::abs(here.x-next.x) + std::abs(here.y-next.y) == 1 &&
                std::all_of(yield_path_.begin(), yield_path_.end(), valid)) return true;
        }
    }
    yield_path_ = soloPath(id, goal, module, occupied);
    return !yield_path_.empty();
}

bool Router::selectReachableLeader(DropletPair& pair, const Occupancy& occupied) {
    if (canLead(pair[0], occupied)) return true;
    if (!canLead(pair[1], occupied)) return false;
    std::swap(pair[0], pair[1]);
    return true;
}

// Use the same online detector as the joint planner. Only the waiting agent's
// candidate set changes. The leader still uses ordinary single-agent detours.
void Router::updateOrderedPair(const Occupancy& occupied) {
    const bool reachable = yield_order_ == YieldOrder::Reachable;
    if (ordered_pair_ && tasks_.count(ordered_pair_->front()) &&
        tasks_.count(ordered_pair_->back())) {
        if (reachable) {
            const auto previous = ordered_pair_->front();
            if (!selectReachableLeader(*ordered_pair_, occupied)) ordered_pair_.reset();
            else if (ordered_pair_->front() != previous) detours_.erase(previous);
        }
        return;
    }
    yield_path_.clear();
    ++pair_tick_;
    ordered_pair_ = mutuallyBlockedPair(occupied);
    if (!ordered_pair_) return;
    auto& [leader, waiter] = *ordered_pair_;
    const bool lower_first = reachable || yield_order_ == YieldOrder::LowerFirst;
    if ((leader < waiter) != lower_first)
        std::swap(leader, waiter);
    if (reachable && !selectReachableLeader(*ordered_pair_, occupied)) {
        ordered_pair_.reset();
        return;
    }
    detours_.erase(waiter);
}

void Router::planPibt(const Occupancy& occupied, RouteDecisionTrace* trace) {
    used_pibt_ = true;
    if (yield_order_ != YieldOrder::Independent) updateOrderedPair(occupied);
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
        const bool protocol = protocolPibt();
        const int allowed = protocol ? reservedFor(droplet) : 0;
        if (allowed && allowed != tasks_.at(droplet).module_id)
            throw std::logic_error("reservation does not match assigned module");
        const auto& field = fieldFor(target, allowed);
        const bool watched = trace && trace->droplet == droplet;
        if (watched) {
            trace->from = current;
            trace->target = target;
            trace->action = "pibt";
            trace->layout_version = field_snapshot_->version;
            trace->field_version = field_versions_.at({index(target), allowed});
        }
        auto& candidates = agents.emplace_back(PibtAgent{droplet, current, {}}).candidates;
        const auto consider = [&](Point next) {
            if (const auto* reason = positionRejection(next, droplet, occupied)) {
                if (watched) trace->candidates.push_back({next, reason});
                return;
            }
            const auto cell = index(next);
            if (protocol && upcomingBlocks(next, allowed)) {
                if (watched) trace->candidates.push_back({next, "reserved_module"});
                return;
            }
            if (protocol && !(next == current) && field[cell] == std::numeric_limits<int>::max()) {
                if (watched) trace->candidates.push_back({next, "unreachable"});
                return;
            }
            const auto present = occupied.current[cell];
            // This dependency is available only if the physical rule allows entry into an occupied cell.
            candidates.push_back({next, present == droplet ? 0 : present});
            if (watched) trace->candidates.push_back({next, {}, field[cell]});
        };
        if (ordered_pair_ && droplet == ordered_pair_->back()) {
            consider(current);
            if (candidates.empty()) throw std::logic_error("ordered wait is unsafe");
            continue;
        }
        for (const auto next : neighbors(current)) consider(next);
        consider(current);
        std::stable_sort(candidates.begin(), candidates.end(), [&](PibtCandidate left, PibtCandidate right) {
            return field[index(left.destination)] < field[index(right.destination)];
        });
        if (usesDetours()) {
            const auto detour = nextDetourMove(droplet, target, allowed, occupied);
            if (!detour) continue;
            const auto best = std::find_if(candidates.begin(), candidates.end(),
                [&](const auto& c) { return c.destination == *detour; });
            if (best != candidates.end()) std::rotate(candidates.begin(), best, best + 1);
        }
    }

    if (usesInheritance()) inheritPriority(agents);
    const auto assigned = assignPibtStep(agents, geometry_);
    pibt_stats_ = assigned.stats;
    if (!assigned.complete) throw std::logic_error("PIBT could not assign a safe waiting or movement step");
    if (usesInheritance()) rememberClearance(assigned,agents);
    for (std::size_t i = 0; i < agents.size(); ++i) {
        const auto& agent = agents[i];
        pending_.push_back({agent.droplet, agent.current, assigned.destinations[i]});
        if (trace && trace->droplet == agent.droplet) trace->chosen = assigned.destinations[i];
    }
}

}  // namespace dmf
