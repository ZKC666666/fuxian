#pragma once

#include "dmf/router.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace delay_pilot {
using State = std::array<dmf::Point, 4>;
using Goals = std::array<dmf::Point, 2>;
using Pair = std::array<dmf::DropletId, 2>;
using Plan = std::deque<std::array<dmf::MoveCommand, 2>>;
enum class Method { Bfs, Astar, Sliced };
enum class Result { Waiting, Found, Exhausted };

struct Counters {
    int attempts = 0, expanded = 0, stored = 0, waits = 0, length = 0;
    bool truncated = false;
};

class JointSearch {
    struct Node {
        State state;
        int cost, parent;
    };
    using Entry = std::tuple<int, int, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open_;
    std::unordered_map<std::uint64_t, int> seen_;
    std::vector<Node> nodes_;
    Pair ids_;
    Goals goals_;
    int width_;
    std::size_t limit_;

    std::uint64_t key(const State& state) const {
        std::uint64_t result = 0;
        for (auto p : state) result = (result << 16) | (p.y * width_ + p.x);
        return result;
    }

    int estimate(const State& state) const {
        int bound = 0;
        for (int i = 0; i < 2; ++i)
            bound = std::max(bound, std::abs(state[i].x - goals_[i].x) +
                                     std::abs(state[i].y - goals_[i].y));
        return bound;
    }

    void offer(const State& state, int cost, int parent, Counters& stats) {
        const auto code = key(state);
        auto it = seen_.find(code);
        int id = static_cast<int>(nodes_.size());
        if (it == seen_.end()) {
            if (nodes_.size() >= limit_) {
                stats.truncated = true;
                return;
            }
            seen_.emplace(code, id);
            nodes_.push_back({state, cost, parent});
            ++stats.stored;
        } else {
            id = it->second;
            if (cost >= nodes_[id].cost) return;
            nodes_[id] = {state, cost, parent};
        }
        const int h = estimate(state);
        open_.emplace(cost + h, h, id);
    }

    void restore(int id, Plan& plan) const {
        for (; id != 0; id = nodes_[id].parent) {
            const auto& s = nodes_[id].state;
            plan.push_front({{{ids_[0], s[2], s[0]}, {ids_[1], s[3], s[1]}}});
        }
    }

public:
    JointSearch(Pair ids, const State& start, Goals goals, int width, int height,
                std::size_t limit, Counters& stats)
        : ids_(ids), goals_(goals), width_(width), limit_(limit) {
        if (width > 65536 / height) throw std::invalid_argument("board too large for state key");
        nodes_.reserve(limit);
        seen_.reserve(limit);
        offer(start, 0, -1, stats);
    }

    bool matches(Pair ids, const State& state, Goals goals) const {
        return ids == ids_ && goals == goals_ && nodes_[0].state[0] == state[0] &&
               nodes_[0].state[1] == state[1];
    }

    template<class Choices, class Safe>
    Result advance(const Choices& choices, const Safe& safe, bool sliced, Plan& plan, Counters& stats) {
        constexpr int slice = 64;
        int expanded = 0;
        while (!open_.empty()) {
            const auto [f, h, id] = open_.top();
            open_.pop();
            const auto node = nodes_[id];
            if (f - h != node.cost) continue;
            if (h == 0) {
                restore(id, plan);
                stats.length = static_cast<int>(plan.size());
                return Result::Found;
            }
            ++stats.expanded;
            const auto& s = node.state;
            const auto first = choices(s[0], 0);
            const auto second = choices(s[1], 1);
            for (const auto a : first)
                for (const auto b : second)
                    if (safe(a, b, s)) offer({a, b, s[0], s[1]}, node.cost + 1, id, stats);
            if (sliced && ++expanded == slice && !open_.empty()) {
                ++stats.waits;
                return Result::Waiting;
            }
        }
        return Result::Exhausted;
    }
};

struct Probe {
    Method method;
    Counters stats;
    std::optional<JointSearch> active;
};

inline thread_local Probe* probe = nullptr;
}  // namespace delay_pilot
