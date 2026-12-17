#include "dmf/router.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace dmf {

bool Router::matchesCrossSnapshot(const CrossSnapshot& snapshot) const {
    return snapshot.layout == field_snapshot_->version && snapshot.current == positions_ &&
           snapshot.previous == previous_positions_;
}

void Router::planCrossStep(Occupancy& occupied, RouteClock::time_point deadline) {
    if (routing_mode_ == RoutingMode::ProtocolCross && cross_request_ &&
        (!tasks_.count(cross_request_->droplets[0]) || !tasks_.count(cross_request_->droplets[1])))
        cross_request_.reset();
    if (cross_blocked_ && matchesCrossSnapshot(*cross_blocked_)) {
        cross_stats_.event = "blocked_snapshot";
        return;
    }
    if (!cross_request_) {
        ++pair_tick_;
        const auto pair = mutuallyBlockedPair(occupied);
        if (!pair) return;
        auto droplets = *pair;
        const auto priority = [&](DropletId id) { return std::pair{pibt_task_start_.at(id), id}; };
        if (priority(droplets[1]) < priority(droplets[0])) std::swap(droplets[0], droplets[1]);
        const LocalPositions goals{tasks_.at(droplets[0]).target, tasks_.at(droplets[1]).target, {}};
        std::array<int, 3> limits{};
        for (std::size_t i = 0; i < droplets.size(); ++i) {
            const auto& field = fieldFor(goals[i], reservedFor(droplets[i]));
            const int opposite_cost = field[index(positions_.at(droplets[1 - i]))];
            // Return control once both have cleared the other's original blocking position.
            if (opposite_cost != std::numeric_limits<int>::max()) limits[i] = std::max(0, opposite_cost - 1);
        }
        cross_request_ = CrossRequest{{droplets[0], droplets[1], 0}, goals, limits};
        ++cross_stats_.pair_requests;
    }
    if (replayCrossStep(occupied)) {
        cross_stats_.event = "reserved_step";
        return;
    }
    cross_request_->steps.clear();
    if (!cross_request_->search || !matchesCrossSnapshot(cross_request_->search->snapshot)) {
        startCrossSearch(occupied);
    }
    advanceCrossSearch(deadline);
    if (cross_stats_.event == "found") {
        if (!replayCrossStep(occupied)) cross_request_.reset();
    } else if (cross_stats_.event == "exhausted" || cross_stats_.event == "state_limit") {
        auto& request = *cross_request_;
        const auto candidate = request.search->parked_candidate;
        if (cross_stats_.event == "exhausted" && request.droplets.back() == 0 && candidate != 0) {
            request.droplets.back() = candidate;
            request.goals.back() = parked_homes_.at(candidate);
            request.search.reset();
            ++cross_stats_.parked_requests;
            cross_stats_.event = "parked_request";
            holdCrossParticipants(occupied);
            return;
        }
        cross_blocked_ = std::move(request.search->snapshot);
        const auto parked = request.droplets.back();
        if (parked == 0 || positions_.count(parked) == 0 ||
            positions_.at(parked) == parked_homes_.at(parked)) cross_request_.reset();
        else request.search.reset();  // A displaced parked droplet still needs to return.
    } else {
        holdCrossParticipants(occupied);
    }
}

void Router::startCrossSearch(const Occupancy& occupied) {
    auto& request = *cross_request_;
    CrossSearch search;
    search.snapshot = {positions_, previous_positions_, field_snapshot_->version};
    search.fixed = occupied;
    LocalPositions current{}, previous{};
    for (std::size_t i = 0; i < request.droplets.size(); ++i) {
        const auto droplet = request.droplets[i];
        const auto position = positions_.find(droplet);
        if (position == positions_.end()) continue;
        current[i] = position->second;
        const auto old = previous_positions_.find(droplet);
        previous[i] = old == previous_positions_.end() ? current[i] : old->second;
        search.fixed.current[index(current[i])] = 0;
        auto& historical = search.fixed.previous[index(previous[i])];
        if (historical == droplet) historical = 0;
    }
    search.nodes.push_back({current, previous, 0, 0});
    search.best.emplace(LocalKey{index(current[0]), index(current[1]), index(current[2]),
                                 index(previous[0]), index(previous[1]), index(previous[2])}, 0);
    search.frontier.emplace(0, 0, 0);
    request.search = std::move(search);
}

void Router::advanceCrossSearch(RouteClock::time_point deadline) {
    auto& request = *cross_request_;
    auto& search = *request.search;
    std::array<const std::vector<int>*, 3> fields{};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (positions_.count(request.droplets[i]))
            fields[i] = &fieldFor(request.goals[i], reservedFor(request.droplets[i]));
    }
    const auto remaining = [&](const LocalPositions& positions) {
        int cost = 0;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (!fields[i]) continue;
            const auto distance = (*fields[i])[index(positions[i])];
            if (distance == std::numeric_limits<int>::max()) return distance;
            cost = std::max(cost, distance - request.limits[i]);
        }
        return cost;
    };
    const auto safeMove = [&](const LocalPositions& next, const CrossNode& before) {
        for (std::size_t i = 0; i < next.size(); ++i) {
            if (!fields[i]) continue;
            for (std::size_t j = 0; j < i; ++j) {
                if (!fields[j]) continue;
                if (!geometry_.separated(next[i], next[j]) ||
                    !geometry_.separated(next[i], before.current[j]) ||
                    !geometry_.separated(next[j], before.current[i]) ||
                    !geometry_.separated(next[i], before.previous[j]) ||
                    !geometry_.separated(next[j], before.previous[i])) return false;
            }
        }
        return true;
    };
    const auto key = [&](const CrossNode& node) {
        return LocalKey{index(node.current[0]), index(node.current[1]), index(node.current[2]),
                        index(node.previous[0]), index(node.previous[1]), index(node.previous[2])};
    };
    const auto readyForPibt = [&](const CrossNode& node) {
        if (remaining(node.current) != 0) return false;
        for (std::size_t i = 0; i < 2; ++i) {
            if (!fields[i] || node.current[i] == request.goals[i]) continue;
            const auto current = node.current[i];
            bool can_advance = false;
            for (const auto next : neighbors(current)) {
                if (!legal(next, request.droplets[i], search.fixed) ||
                    upcomingBlocks(next, reservedFor(request.droplets[i])) ||
                    (*fields[i])[index(next)] >= (*fields[i])[index(current)]) continue;
                auto proposed = node.current;
                proposed[i] = next;
                if (safeMove(proposed, node)) {
                    can_advance = true;
                    break;
                }
            }
            if (!can_advance) return false;
        }
        return true;
    };

    constexpr int expansions_per_step = 64;
    constexpr std::size_t state_limit = 4096;
    while (!search.frontier.empty() && cross_stats_.expansions < expansions_per_step &&
           RouteClock::now() < deadline) {
        const auto cursor = std::get<2>(search.frontier.top());
        search.frontier.pop();
        const auto node = search.nodes[cursor];
        if (search.best.at(key(node)) != node.elapsed) continue;
        ++cross_stats_.expansions;
        if (readyForPibt(node)) {
            for (auto next = cursor; next != 0; next = search.nodes[next].parent) {
                const auto& position = search.nodes[next];
                YieldStep moves;
                for (std::size_t i = 0; i < moves.size(); ++i) {
                    moves[i] = {request.droplets[i], position.previous[i], position.current[i]};
                }
                request.steps.push_front(moves);
            }
            request.search.reset();
            cross_stats_.event = "found";
            return;
        }
        std::array<std::vector<Point>, 3> choices;
        for (std::size_t i = 0; i < choices.size(); ++i) {
            const auto point = node.current[i];
            choices[i].push_back(point);
            if (!fields[i] || (i < 2 && point == request.goals[i])) continue;
            for (const auto next : neighbors(point)) {
                if (legal(next, request.droplets[i], search.fixed) &&
                    !upcomingBlocks(next, reservedFor(request.droplets[i]))) {
                    choices[i].push_back(next);
                } else if (i < 2 && request.droplets.back() == 0 &&
                           search.parked_candidate == 0 && !parked_homes_.empty()) {
                    search.parked_candidate = parkedBlocker(next, search.fixed);
                }
            }
        }
        for (const auto a : choices[0]) {
            for (const auto b : choices[1]) {
                for (const auto c : choices[2]) {
                    const CrossNode next{{a, b, c}, node.current, node.elapsed + 1, cursor};
                    if (!safeMove(next.current, node)) continue;
                    const auto next_key = key(next);
                    const auto known = search.best.find(next_key);
                    if (known != search.best.end() && known->second <= next.elapsed) continue;
                    if (search.nodes.size() == state_limit) {
                        search.clipped = true;
                        continue;
                    }
                    const auto distance = remaining(next.current);
                    if (distance == std::numeric_limits<int>::max()) continue;
                    search.best.insert_or_assign(next_key, next.elapsed);
                    // Prefer earlier progress by the requesting droplet among equally short plans.
                    const auto priority_cost = fields[0] ? (*fields[0])[index(a)] : 0;
                    search.frontier.emplace(next.elapsed + distance, priority_cost, search.nodes.size());
                    search.nodes.push_back(next);
                }
            }
        }
    }
    cross_stats_.paused = !search.frontier.empty();
    cross_stats_.event = cross_stats_.paused ? "search_wait" : search.clipped ? "state_limit" : "exhausted";
}

bool Router::replayCrossStep(Occupancy& occupied) {
    auto& request = *cross_request_;
    if (request.steps.empty()) return false;
    const auto& step = request.steps.front();
    for (std::size_t i = 0; i < step.size(); ++i) {
        const auto& move = step[i];
        const auto actual = positions_.find(move.droplet);
        if (actual == positions_.end()) continue;
        if (!(actual->second == move.from) || !legal(move.to, move.droplet, occupied) ||
            upcomingBlocks(move.to, reservedFor(move.droplet))) return false;
        for (std::size_t j = 0; j < i; ++j) {
            if (positions_.count(step[j].droplet) && !geometry_.separated(move.to, step[j].to)) return false;
        }
    }
    for (const auto& move : step) {
        if (tasks_.count(move.droplet) == 0 &&
            (move.droplet == 0 || move.droplet != request.droplets.back() ||
             positions_.count(move.droplet) == 0)) continue;
        occupied.planned[index(move.to)] = move.droplet;
        pending_.push_back(move);
    }
    request.issued = true;
    return true;
}

void Router::holdCrossParticipants(Occupancy& occupied) {
    for (const auto droplet : cross_request_->droplets) {
        if (tasks_.count(droplet) == 0 &&
            (droplet == 0 || droplet != cross_request_->droplets.back() || positions_.count(droplet) == 0)) continue;
        const auto current = positions_.at(droplet);
        if (!legal(current, droplet, occupied)) throw std::logic_error("cross-step wait is unsafe");
        occupied.planned[index(current)] = droplet;
        pending_.push_back({droplet, current, current});
    }
}

void Router::applyCrossFeedback(const DropletPositions& observed) {
    if (!cross_request_ || !cross_request_->issued) return;
    auto& request = *cross_request_;
    request.issued = false;
    const auto& step = request.steps.front();
    const bool matched = std::all_of(step.begin(), step.end(), [&](const MoveCommand& move) {
        const auto actual = observed.find(move.droplet);
        return actual == observed.end() || actual->second == move.to;
    });
    if (matched) {
        request.steps.pop_front();
        if (request.steps.empty()) cross_request_.reset();
    } else {
        request.steps.clear();
        request.search.reset();
    }
}

}  // namespace dmf
