#include "dmf/router.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <queue>
#include <stdexcept>

namespace dmf {

void Router::allowParkedYield(DropletId droplet) {
    const auto position = positions_.find(droplet);
    if (!pending_.empty() || position == positions_.end() || tasks_.count(droplet) != 0 ||
        (parked_yield_ && parked_yield_->droplets.back() == droplet)) {
        throw std::invalid_argument("yield permission requires an idle parked droplet");
    }
    parked_homes_.emplace(droplet, position->second);
}

DropletId Router::parkedBlocker(Point candidate, const Occupancy& fixed) const {
    if (!contains(candidate) || blocked_[index(candidate)]) return 0;
    const int radius = geometry_.anchorSeparation() - 1;
    const int last_x = candidate.x + std::min(radius, width_ - 1 - candidate.x);
    const int last_y = candidate.y + std::min(radius, height_ - 1 - candidate.y);
    DropletId blocker = 0;
    for (int y = std::max(0, candidate.y - radius); y <= last_y; ++y) {
        for (int x = std::max(0, candidate.x - radius); x <= last_x; ++x) {
            const auto occupied = fixed.current[index({x, y})];
            if (occupied == 0) continue;
            if ((blocker != 0 && occupied != blocker) || parked_homes_.count(occupied) == 0 ||
                tasks_.count(occupied) != 0) return 0;
            blocker = occupied;
        }
    }
    // Historical occupancy alone calls for waiting, not enlisting a parked droplet.
    if (blocker == 0) return 0;
    for (int y = std::max(0, candidate.y - radius); y <= last_y; ++y) {
        for (int x = std::max(0, candidate.x - radius); x <= last_x; ++x) {
            const auto cell = index({x, y});
            if ((fixed.previous[cell] != 0 && fixed.previous[cell] != blocker) ||
                (fixed.planned[cell] != 0 && fixed.planned[cell] != blocker)) return 0;
        }
    }
    return blocker;
}

bool Router::planParkedYield(Occupancy& occupied) {
    const auto parked = parked_yield_->droplets.back();
    const auto position = positions_.find(parked);
    if (position == positions_.end()) {
        parked_homes_.erase(parked);
        parked_yield_.reset();
        return false;
    }
    if (!upcoming_blockages_.empty() || !evacuation_targets_.empty()) {
        parked_yield_->steps.clear();
        return false;
    }
    if (replayParkedYield(occupied)) return true;
    parked_yield_->steps.clear();
    if (searchParkedYield(occupied) && replayParkedYield(occupied)) return true;
    if (position->second == parked_homes_.at(parked)) parked_yield_.reset();
    return false;
}

bool Router::replayParkedYield(Occupancy& occupied) {
    auto& yield = *parked_yield_;
    if (yield.steps.empty()) return false;
    const auto& step = yield.steps.front();
    for (std::size_t i = 0; i < step.size(); ++i) {
        const auto& move = step[i];
        const auto current = positions_.find(move.droplet);
        if (current == positions_.end()) continue;
        if (!(current->second == move.from) || !legal(move.to, move.droplet, occupied)) return false;
        for (std::size_t j = 0; j < i; ++j) {
            if (positions_.count(step[j].droplet) != 0 && !geometry_.separated(move.to, step[j].to)) {
                return false;
            }
        }
    }
    for (const auto& move : step) {
        if (move.droplet != yield.droplets.back() && tasks_.count(move.droplet) == 0) continue;
        occupied.planned[index(move.to)] = move.droplet;
        pending_.push_back(move);
    }
    yield.issued = true;
    return true;
}

void Router::applyParkedYieldFeedback(const DropletPositions& observed) {
    if (!parked_yield_ || !parked_yield_->issued) return;
    auto& yield = *parked_yield_;
    yield.issued = false;
    const auto& step = yield.steps.front();
    const bool matched = std::all_of(step.begin(), step.end(), [&](const MoveCommand& move) {
        const auto actual = observed.find(move.droplet);
        return actual == observed.end() || actual->second == move.to;
    });
    if (matched) yield.steps.pop_front();
    else yield.steps.clear();
    const auto parked = yield.droplets.back();
    if (yield.steps.empty() && observed.at(parked) == parked_homes_.at(parked)) parked_yield_.reset();
}

bool Router::searchParkedYield(const Occupancy& occupied) {
    const auto began = std::chrono::steady_clock::now();
    auto& yield = *parked_yield_;
    parked_search_ = ParkedYieldSearchTrace{yield.droplets.back(), yield.blocked, yield.candidate,
                                           0, 0, {}};
    using Positions = std::array<Point, 3>;
    using StateKey = std::array<int, 6>;
    struct Node {
        Positions current;
        Positions previous;
        std::size_t parent;
        int elapsed;
    };

    Positions start{}, previous{}, goals{};
    std::array<bool, 3> present{};
    auto fixed = occupied;
    for (std::size_t i = 0; i < start.size(); ++i) {
        const auto droplet = yield.droplets[i];
        const auto position = positions_.find(droplet);
        if (position == positions_.end()) continue;
        present[i] = true;
        start[i] = position->second;
        const auto old = previous_positions_.find(droplet);
        previous[i] = old == previous_positions_.end() ? start[i] : old->second;
        const auto task = tasks_.find(droplet);
        goals[i] = task == tasks_.end() ? start[i] : task->second.target;
        fixed.current[index(start[i])] = 0;
        auto& historical = fixed.previous[index(previous[i])];
        if (historical == droplet) historical = 0;
    }
    goals.back() = parked_homes_.at(yield.droplets.back());
    const auto key = [&](const Node& node) {
        return StateKey{index(node.current[0]), index(node.current[1]), index(node.current[2]),
                        index(node.previous[0]), index(node.previous[1]), index(node.previous[2])};
    };
    const auto remaining = [&](const Positions& positions) {
        int distance = 0;
        for (std::size_t i = 0; i < positions.size(); ++i) {
            const auto point = positions[i];
            distance = std::max(distance, std::abs(point.x - goals[i].x) + std::abs(point.y - goals[i].y));
        }
        return distance;
    };
    const auto safeMove = [&](const Positions& next, const Node& before) {
        for (std::size_t i = 0; i < next.size(); ++i) {
            if (!present[i]) continue;
            for (std::size_t j = 0; j < i; ++j) {
                if (!present[j]) continue;
                if (!geometry_.separated(next[i], next[j]) ||
                    !geometry_.separated(next[i], before.current[j]) ||
                    !geometry_.separated(next[j], before.current[i]) ||
                    !geometry_.separated(next[i], before.previous[j]) ||
                    !geometry_.separated(next[j], before.previous[i])) return false;
            }
        }
        return true;
    };

    constexpr std::size_t state_limit = 4096;
    std::vector<Node> nodes{{start, previous, 0, 0}};
    std::map<StateKey, int> best{{key(nodes.front()), 0}};
    using Priority = std::tuple<int, int, std::size_t>;
    std::priority_queue<Priority, std::vector<Priority>, std::greater<Priority>> frontier;
    frontier.emplace(remaining(start), 0, 0);
    bool at_limit = false;
    const auto finish = [&](std::string_view outcome) {
        parked_search_->outcome = outcome;
        parked_search_->states = nodes.size();
        parked_search_->nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - began).count();
    };
    while (!frontier.empty()) {
        const auto cursor = std::get<2>(frontier.top());
        frontier.pop();
        const auto node = nodes[cursor];
        if (best.at(key(node)) != node.elapsed) continue;
        if (node.current == goals) {
            for (auto cursor_to_goal = cursor; cursor_to_goal != 0;) {
                const auto& next = nodes[cursor_to_goal];
                YieldStep moves;
                for (std::size_t i = 0; i < moves.size(); ++i) {
                    moves[i] = {yield.droplets[i], next.previous[i], next.current[i]};
                }
                yield.steps.push_front(moves);
                cursor_to_goal = next.parent;
            }
            finish("found");
            return true;
        }
        std::array<std::vector<Point>, 3> options;
        for (std::size_t i = 0; i < options.size(); ++i) {
            const auto point = node.current[i];
            options[i].push_back(point);
            // The parked droplet can leave home. Completed transport tasks stay at their targets.
            if (!present[i] || (i < 2 && point == goals[i])) continue;
            for (const auto next : neighbors(point)) {
                if (legal(next, yield.droplets[i], fixed)) options[i].push_back(next);
            }
        }
        for (const auto a : options[0]) {
            for (const auto b : options[1]) {
                for (const auto c : options[2]) {
                    Node next{{a, b, c}, node.current, cursor, node.elapsed + 1};
                    if (!safeMove(next.current, node)) continue;
                    const auto next_key = key(next);
                    const auto known = best.find(next_key);
                    if (known != best.end() && known->second <= next.elapsed) continue;
                    if (nodes.size() == state_limit) {
                        at_limit = true;
                        continue;
                    }
                    best.insert_or_assign(next_key, next.elapsed);
                    frontier.emplace(next.elapsed + remaining(next.current), -next.elapsed, nodes.size());
                    nodes.push_back(next);
                }
            }
        }
    }
    finish(at_limit ? "state_limit" : "exhausted");
    return false;
}

}  // namespace dmf
