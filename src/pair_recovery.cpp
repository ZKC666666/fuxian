#include "dmf/router.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>

namespace dmf {

bool Router::replayPairStep(const Occupancy& occupied, RouteDecisionTrace* trace) {
    if (pair_plan_.empty()) return false;
    const auto& step = pair_plan_.front();
    const bool valid = std::all_of(step.begin(), step.end(), [&](const MoveCommand& move) {
        const auto current = positions_.find(move.droplet);
        return current != positions_.end() && current->second == move.from &&
               legal(move.to, move.droplet, occupied);
    });
    if (!valid) {
        pair_plan_.clear();
        return false;
    }
    for (const auto& move : step) {
        if (tasks_.count(move.droplet) == 0) continue;
        pending_.push_back(move);
        if (trace && trace->droplet == move.droplet) {
            trace->from = move.from;
            trace->target = tasks_.at(move.droplet).target;
            trace->chosen = move.to;
            trace->action = "pair_recovery";
            trace->layout_version = field_snapshot_->version;
        }
    }
    pair_plan_.pop_front();
    return !pending_.empty();
}

bool Router::recoverPair(const Occupancy& occupied, RouteDecisionTrace* trace) {
    if (!upcoming_blockages_.empty() || !evacuation_targets_.empty()) {
        pair_history_.clear();
        pair_plan_.clear();
        return false;
    }
    if (replayPairStep(occupied, trace)) return true;
    if (tasks_.size() != 2 || tasks_.begin()->second.target == tasks_.rbegin()->second.target) {
        pair_history_.clear();
        return false;
    }
    const std::array<DropletId, 2> droplets{tasks_.begin()->first, tasks_.rbegin()->first};
    const std::array<Point, 2> goals{tasks_.at(droplets[0]).target, tasks_.at(droplets[1]).target};
    PairState start{};
    for (int i = 0; i < 2; ++i) {
        const auto previous = previous_positions_.find(droplets[i]);
        start[i] = positions_.at(droplets[i]);
        start[i + 2] = previous == previous_positions_.end() ? start[i] : previous->second;
    }
    constexpr std::size_t history_limit = 32;
    const auto previous_observation = std::find_if(
        pair_history_.begin(), pair_history_.end(),
        [&](const PairObservation& observation) { return observation.state == start; });
    if (previous_observation == pair_history_.end()) {
        if (pair_history_.size() == history_limit) pair_history_.pop_front();
        pair_history_.push_back({start});
        return false;
    }
    if (previous_observation->searched) return false;
    previous_observation->searched = true;
    ++detour_searches_;

    // Other droplets remain stationary during this search. Keep their historical clearance.
    auto fixed = occupied;
    for (int i = 0; i < 2; ++i) {
        fixed.current[index(start[i])] = 0;
        auto& old = fixed.previous[index(start[i + 2])];
        if (old == droplets[i]) old = 0;
    }
    const auto separated = [&](Point a, Point b) {
        return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)) >= minimum_separation_;
    };
    const auto safeMove = [&](Point a, Point b, const PairState& state) {
        return separated(a, b) && separated(a, state[1]) && separated(b, state[0]) &&
               separated(a, state[3]) && separated(b, state[2]);
    };
    const auto candidates = [&](Point point, int i) {
        const auto adjacent = neighbors(point);
        std::vector<Point> result{point};
        if (!(point == goals[i])) {
            for (auto next : adjacent) if (legal(next, droplets[i], fixed)) result.push_back(next);
        }
        return result;
    };
    struct Node {
        PairState state;
        std::size_t parent;
    };
    constexpr std::size_t search_limit = 4096;
    std::vector<Node> search{{start, 0}};
    std::set<std::array<int, 4>> seen;
    const auto key = [&](const PairState& s) {
        return std::array<int, 4>{index(s[0]), index(s[1]), index(s[2]), index(s[3])};
    };
    seen.insert(key(start));
    for (std::size_t node = 0; node < search.size(); ++node) {
        const auto state = search[node].state;
        if (state[0] == goals[0] && state[1] == goals[1]) {
            pair_history_.clear();
            for (auto cursor = node; cursor != 0; cursor = search[cursor].parent) {
                const auto& next = search[cursor].state;
                pair_plan_.push_front({{{droplets[0], next[2], next[0]},
                                        {droplets[1], next[3], next[1]}}});
            }
            return replayPairStep(occupied, trace);
        }
        const auto first = candidates(state[0], 0);
        const auto second = candidates(state[1], 1);
        for (const auto a : first) {
            for (const auto b : second) {
                const PairState next{a, b, state[0], state[1]};
                if (search.size() < search_limit && safeMove(a, b, state) &&
                    seen.insert(key(next)).second) {
                    search.push_back({next, node});
                }
            }
        }
    }
    ++pair_recovery_failures_;
    return false;
}

}  // namespace dmf
