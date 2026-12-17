#pragma once

#include "dmf/router.hpp"
#include <algorithm>
#include <limits>
#include <sstream>

namespace dmf {
struct StallObserver {
    struct Sample {
        int tick, threshold, id, module, distance;
        Point at, goal;
        std::string label, blockers, cycle;
    };
    struct Evidence {
        std::set<int> blockers, required;
        bool blocked = false, queue = false;
    };

    inline static thread_local StallObserver* current = nullptr;
    std::map<int, int> since;
    std::vector<Sample> events;
    int first = 0;
    int special = 0;

    static std::array<int,2> orderedPair(const Router& r) {
        return r.ordered_pair_.value_or(std::array<int,2>{});
    }

    static void activate(Router& r, RoutingMode next, YieldOrder order) {
        if (r.routing_mode_ != RoutingMode::ProtocolPibt || !r.pending_.empty())
            throw std::logic_error("invalid recovery handoff");
        if (order != YieldOrder::Independent && next != RoutingMode::ProtocolSolo)
            throw std::logic_error("ordered yield requires single-agent routing");
        r.yield_order_ = order;
        r.routing_mode_ = next;
        r.detours_.clear();
    }

    static Evidence inspect(const Router& r, int id) {
        const auto pos = r.positions_.at(id);
        const auto goal = r.tasks_.at(id).target;
        const auto& field = r.fields_.at({r.index(goal), r.reservedFor(id)});
        Evidence e;
        if (field[r.index(pos)] == std::numeric_limits<int>::max()) return e;
        for (auto next : r.neighbors(pos)) {
            if (!r.contains(next) || field[r.index(next)] >= field[r.index(pos)]) continue;
            std::set<int> local;
            for (const auto& [other, q] : r.positions_) {
                if (id == other || r.geometry_.separated(next, q)) continue;
                local.insert(other);
                const auto it = r.tasks_.find(other);
                if (it != r.tasks_.end() && it->second.target == goal) e.queue = true;
            }
            if (local.empty()) return {};
            if (!e.blocked) e.required = local;
            else {
                for (auto it = e.required.begin(); it != e.required.end();)
                    if (!local.count(*it)) it = e.required.erase(it);
                    else ++it;
            }
            e.blocked = true;
            e.blockers.insert(local.begin(), local.end());
        }
        return e;
    }

    static int independentDistance(const Router& r, int id) {
        const int module = r.reservedFor(id);
        const auto goal = r.tasks_.at(id).target;
        const auto start = r.positions_.at(id);
        std::vector<int> dist(r.blocked_.size(), -1);
        for (const auto& [other, q] : r.positions_) {
            if (id == other) continue;
            const int radius = r.geometry_.anchorSeparation() - 1;
            for (int x = q.x-radius; x <= q.x+radius; ++x)
                for (int y = q.y-radius; y <= q.y+radius; ++y)
                    if (r.contains({x,y})) dist[r.index({x,y})] = -2;
        }
        if (dist[r.index(goal)] == -2) return -1;
        std::queue<Point> open;
        open.push(start);
        dist[r.index(start)] = 0;
        while (!open.empty()) {
            const auto p = open.front();
            open.pop();
            for (auto next : r.neighbors(p)) {
                if (!r.contains(next) || r.blocked_[r.index(next)] ||
                    r.upcomingBlocks(next,module) || dist[r.index(next)] != -1) continue;
                const auto d = dist[r.index(p)]+1;
                if (next == goal) return d;
                dist[r.index(next)] = d;
                open.push(next);
            }
        }
        return -1;
    }

    static std::string ids(const std::set<int>& members) {
        std::ostringstream out;
        for (int id : members) out << id << ' ';
        return out.str();
    }

    void sample(const Router& r, int tick, int threshold) {
        std::map<int, Evidence> evidence;
        std::map<int, std::set<int>> reach;
        for (const auto& [id, start] : since) {
            if (tick-start+1 < threshold) continue;
            evidence.emplace(id, inspect(r,id));
        }
        for (const auto& [id, e] : evidence) {
            if (e.queue) continue;
            for (const auto other : e.required)
                if (evidence.count(other) && !evidence.at(other).queue)
                    reach[id].insert(other);
        }
        for (const auto& [via, ignored] : evidence)
            for (auto& [id, paths] : reach)
                if (via != id && paths.count(via) && reach.count(via))
                    paths.insert(reach.at(via).begin(), reach.at(via).end());

        for (const auto& [id, e] : evidence) {
            if (tick-since.at(id)+1 != threshold && threshold != 0) continue;
            const auto& task = r.tasks_.at(id);
            std::set<int> cycle;
            for (int other : reach[id])
                if (reach[other].count(id)) cycle.insert(other);
            const int distance = e.blocked && !e.queue ? independentDistance(r,id) : -1;
            const std::string label = !e.blocked ? "other" : e.queue ? "queue" :
                cycle.size() >= 2 ? "mutual" : distance >= 0 ? "solo" : "unclear";
            events.push_back({tick,threshold,id,task.module_id,distance,r.positions_.at(id),
                              task.target,label,ids(e.blockers),ids(cycle)});
            if (!first && threshold == 4 && (label == "solo" || label == "mutual")) first = tick;
        }
    }

    void observe(const Router& r, int tick) {
        if (!r.used_pibt_) {
            ++special;
            since.clear();
            return;
        }
        std::map<int,int> held;
        std::set<int> thresholds;
        for (const auto& move : r.pending_) {
            if (!(move.from == move.to)) continue;
            const int start = since.count(move.droplet) ? since.at(move.droplet) : tick;
            held.emplace(move.droplet,start);
            const int n = tick-start+1;
            if (n == 4 || n == 8 || n == 16) thresholds.insert(n);
        }
        since.swap(held);
        for (int n : thresholds) sample(r,tick,n);
        if (tick == 500) sample(r,tick,0);
    }
};
}  // namespace dmf
