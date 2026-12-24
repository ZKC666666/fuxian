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
    static const auto& liveTasks(const Router& r) { return r.tasks_; }
    static const auto& planned(const Router& r) { return r.pending_; }
    static const auto& positions(const Router& r) { return r.positions_; }
    static const auto& distances(const Router& r,int id) {
        return r.fields_.at({r.index(r.tasks_.at(id).target),r.reservedFor(id)});
    }
    static const auto& obstacles(const Router& r) { return r.blocked_; }
    static const auto& regions(const Router& r) { return r.upcoming_region_; }
    static int allowedRegion(const Router& r,int id) { return r.reservedFor(id); }
    static void logSearches(const Router& r, std::ostream& out, int run, int step) {
        for (const auto& [id,state]:r.detours_) {
            if (state.searchStep!=r.routing_step_ || !state.searchStep) continue;
            out<<run<<','<<step<<','<<id<<','<<state.searchedEarly<<','<<state.remaining.size()<<'\n';
        }
    }
    static std::vector<Point> frozenDetour(const Router& r, int id) {
        return r.soloPath(id,r.tasks_.at(id).target,r.reservedFor(id),r.occupancy());
    }
    static int candidateCost(const Router& r, int id, Point q) {
        if (!r.contains(q)) return -1;
        if (r.blocked_.at(r.index(q))) return -2;
        if (r.upcomingBlocks(q,r.reservedFor(id))) return -3;
        const int cost = fieldCost(r,id,q);
        return cost == std::numeric_limits<int>::max() ? -4 : cost;
    }
    static int fieldCost(const Router& r,int id,Point p) {
        const auto key=std::make_pair(r.index(r.tasks_.at(id).target),r.reservedFor(id));
        return r.fields_.at(key).at(r.index(p));
    }
    static const auto& previous(const Router& r) { return r.previous_positions_; }
    static int searchResult(const Router& r,int id) {
        const auto it=r.detours_.find(id);
        if(it==r.detours_.end() || !it->second.searchStep || it->second.searchStep!=r.routing_step_) return 0;
        return it->second.remaining.empty() ? -1 : 1;
    }
    static int restrictedBy(const Router& r,int id,Point p) {
        if (r.blocked_.at(r.index(p))) return -1;
        return r.upcomingBlocks(p,r.reservedFor(id)) ? r.upcomingRegion(p) : 0;
    }
    static int stationary(const Router& r,int id) {
        const auto it=r.detours_.find(id);
        return it==r.detours_.end() ? -1 : it->second.stationary;
    }
    static void diagnosticOrder(Router& r,YieldOrder order) {
        if (!r.pending_.empty()) throw std::logic_error("order changed after planning");
        r.yield_order_=order;
    }
    std::map<int, int> since;
    std::vector<Sample> events;
    int first = 0;
    int special = 0;

    static std::array<int,2> orderedPair(const Router& r) {
        return r.ordered_pair_.value_or(std::array<int,2>{});
    }

    enum class Wait { Ordered, Queue, Current, History, Planned, Other };

    // Snapshot after planning and before feedback. Test cheaper neighbours
    // cumulatively so one wait tick can never be charged to two constraints.
    static Wait waitReason(const Router& r, int id) {
        if (!r.used_pibt_) return Wait::Other;
        if (orderedPair(r)[1]==id) return Wait::Ordered;
        auto field=r.fields_.find({r.index(r.tasks_.at(id).target),r.reservedFor(id)});
        if (field==r.fields_.end()) return Wait::Other;
        const auto evidence=inspect(r,id);
        if (evidence.blocked) return evidence.queue ? Wait::Queue : Wait::Current;
        const auto pos=r.positions_.at(id);
        const auto& cost=field->second;
        if (cost[r.index(pos)]==std::numeric_limits<int>::max()) return Wait::Other;
        bool clearsCurrent=false, clearsHistory=false;
        for (auto q : r.neighbors(pos)) {
            if (!r.contains(q) || cost[r.index(q)]>=cost[r.index(pos)] ||
                r.blocked_[r.index(q)] || r.upcomingBlocks(q,r.reservedFor(id))) continue;
            const auto blocked=[&](const auto& positions) {
                for (const auto& [other,p] : positions)
                    if (other!=id && r.positions_.count(other) && !r.geometry_.separated(q,p)) return true;
                return false;
            };
            if (blocked(r.positions_)) continue;
            clearsCurrent=true;
            if (blocked(r.previous_positions_)) continue;
            clearsHistory=true;
            if (std::none_of(r.pending_.begin(),r.pending_.end(),[&](const MoveCommand& m){
                return m.droplet!=id && !r.geometry_.separated(q,m.to);
            })) return Wait::Other;
        }
        if (clearsHistory) return Wait::Planned;
        return clearsCurrent ? Wait::History : Wait::Other;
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
