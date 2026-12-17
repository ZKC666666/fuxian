#include "dmf/router.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>

namespace dmf {

void Router::clearPairPlan() {
    pair_plan_.clear();
    pair_step_issued_ = false;
    retrying_pair_step_ = false;
}

void Router::applyPairFeedback(const DropletPositions& observed) {
    if (!pair_step_issued_) return;
    pair_step_issued_ = false;
    const auto& step = pair_plan_.front();
    const auto failed = std::any_of(step.begin(), step.end(), [&](const MoveCommand& move) {
        const auto actual = observed.find(move.droplet);
        return actual != observed.end() && !(actual->second == move.to);
    });
    if (!failed) {
        pair_plan_.pop_front();
        retrying_pair_step_ = false;
        return;
    }

    // When just one droplet was moving, its failure leaves both at their planned origins.
    // A successful retry then recreates both the current and previous positions of this step.
    const auto moving = std::count_if(step.begin(), step.end(), [](const MoveCommand& move) {
        return !(move.from == move.to);
    });
    if (pair_recovery_mode_ == PairRecoveryMode::EarlyWithRetry && !retrying_pair_step_ &&
        pair_plan_.size() > 1 && observed.count(step[0].droplet) != 0 &&
        observed.count(step[1].droplet) != 0 && moving == 1) {
        retrying_pair_step_ = true;
        return;
    }
    clearPairPlan();
}

bool Router::replayPairStep(Occupancy& occupied, RouteDecisionTrace* trace) {
    if (pair_plan_.empty()) return false;
    const auto& step = pair_plan_.front();
    const bool valid = std::all_of(step.begin(), step.end(), [&](const MoveCommand& move) {
        const auto current = positions_.find(move.droplet);
        return current != positions_.end() && current->second == move.from &&
               legal(move.to, move.droplet, occupied);
    });
    if (!valid || !geometry_.separated(step[0].to, step[1].to)) {
        clearPairPlan();
        return false;
    }
    for (const auto& move : step) {
        if (tasks_.count(move.droplet) == 0) continue;
        pending_.push_back(move);
        occupied.planned[index(move.to)] = move.droplet;
        if (trace && trace->droplet == move.droplet) {
            trace->from = move.from;
            trace->target = tasks_.at(move.droplet).target;
            trace->chosen = move.to;
            trace->action = retrying_pair_step_ ? "pair_retry" : "pair_recovery";
            trace->layout_version = field_snapshot_->version;
        }
    }
    if (pending_.empty()) {
        clearPairPlan();
        return false;
    }
    pair_step_issued_ = true;
    return true;
}

DropletId Router::forwardBlocker(DropletId droplet, const Occupancy& occupied) {
    const auto current = positions_.at(droplet);
    const auto target = tasks_.at(droplet).target;
    const int allowed = reservedFor(droplet);
    const auto& field = fieldFor(target, allowed);
    if (field_versions_.at({index(target), allowed}) != field_snapshot_->version) return 0;
    DropletId common_blocker = 0;
    const int radius = geometry_.anchorSeparation() - 1;
    for (const auto next : neighbors(current)) {
        if (!contains(next) || blocked_[index(next)] || upcomingBlocks(next, allowed) ||
            field[index(next)] >= field[index(current)]) continue;
        DropletId blocker = 0;
        for (int y = std::max(0, next.y - radius); y <= std::min(height_ - 1, next.y + radius); ++y) {
            for (int x = std::max(0, next.x - radius); x <= std::min(width_ - 1, next.x + radius); ++x) {
                const auto other = occupied.current[index({x, y})];
                if (other == 0 || other == droplet) continue;
                if (blocker != 0 && blocker != other) return 0;
                blocker = other;
            }
        }
        if (blocker == 0 || (common_blocker != 0 && blocker != common_blocker)) return 0;
        common_blocker = blocker;
    }
    return common_blocker;
}

std::optional<Router::DropletPair> Router::mutuallyBlockedPair(const Occupancy& occupied) {
    std::map<DropletId, DropletId> blocked_by;
    for (const auto& [droplet, task] : tasks_) {
        const auto blocker = forwardBlocker(droplet, occupied);
        const auto reciprocal = blocked_by.find(blocker);
        if (reciprocal != blocked_by.end() && reciprocal->second == droplet &&
            !(task.target == tasks_.at(blocker).target)) {
            const DropletPair pair{blocker, droplet};
            const auto retry = pair_retry_after_.find(pair);
            if (retry == pair_retry_after_.end() || retry->second <= pair_tick_) return pair;
        }
        if (blocker != 0) blocked_by.emplace(droplet, blocker);
    }
    return std::nullopt;
}

Router::PairState Router::pairState(DropletPair droplets) const {
    PairState state{};
    for (int i = 0; i < 2; ++i) {
        const auto previous = previous_positions_.find(droplets[i]);
        state[i] = positions_.at(droplets[i]);
        state[i + 2] = previous == previous_positions_.end() ? state[i] : previous->second;
    }
    return state;
}

bool Router::recoverPair(Occupancy& occupied, RouteDecisionTrace* trace) {
    if (parked_yield_) return planParkedYield(occupied);
    if (!upcoming_blockages_.empty() || !evacuation_targets_.empty()) {
        pair_history_.clear();
        clearPairPlan();
        return false;
    }
    if (replayPairStep(occupied, trace)) return true;
    if (pair_recovery_mode_ != PairRecoveryMode::OnRepetition && tasks_.size() >= 2) {
        ++pair_tick_;
        if (const auto pair = mutuallyBlockedPair(occupied)) {
            constexpr std::size_t early_search_limit = 512;
            if (searchPair(*pair, pairState(*pair), occupied, early_search_limit, trace)) return true;
            // Give other pairs a turn before trying this pair against a changed neighborhood.
            pair_retry_after_[*pair] = pair_tick_ + 4;
            return false;
        }
    }
    if (tasks_.size() != 2 || tasks_.begin()->second.target == tasks_.rbegin()->second.target) {
        pair_history_.clear();
        return false;
    }
    const DropletPair droplets{tasks_.begin()->first, tasks_.rbegin()->first};
    const auto start = pairState(droplets);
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
    constexpr std::size_t recovery_search_limit = 4096;
    return searchPair(droplets, start, occupied, recovery_search_limit, trace);
}

bool Router::searchPair(DropletPair droplets, const PairState& start, Occupancy& occupied,
                        std::size_t search_limit, RouteDecisionTrace* trace) {
    const std::array<Point, 2> goals{tasks_.at(droplets[0]).target, tasks_.at(droplets[1]).target};
    ++detour_searches_;
    ++pair_searches_;

    // Other droplets remain stationary during this search. Keep their historical clearance.
    auto fixed = occupied;
    for (int i = 0; i < 2; ++i) {
        fixed.current[index(start[i])] = 0;
        auto& old = fixed.previous[index(start[i + 2])];
        if (old == droplets[i]) old = 0;
    }
    std::optional<ParkedYield> blocked_yield;
    const auto safeMove = [&](Point a, Point b, const PairState& state) {
        return geometry_.separated(a, b) && geometry_.separated(a, state[1]) &&
               geometry_.separated(b, state[0]) && geometry_.separated(a, state[3]) &&
               geometry_.separated(b, state[2]);
    };
    const auto candidates = [&](Point point, int i) {
        const auto adjacent = neighbors(point);
        std::vector<Point> result{point};
        if (!(point == goals[i])) {
            for (auto next : adjacent) {
                if (legal(next, droplets[i], fixed)) {
                    result.push_back(next);
                } else if (!blocked_yield && !parked_homes_.empty()) {
                    const auto parked = parkedBlocker(next, fixed);
                    if (parked != 0) blocked_yield = ParkedYield{{droplets[0], droplets[1], parked},
                                                               droplets[i], next};
                }
            }
        }
        return result;
    };
    struct Node {
        PairState state;
        std::size_t parent;
    };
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
    if (blocked_yield && search.size() < search_limit) {
        parked_yield_ = std::move(blocked_yield);
        return planParkedYield(occupied);
    }
    return false;
}

}  // namespace dmf
