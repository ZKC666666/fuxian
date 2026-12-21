#pragma once
#include "stall_observer.hpp"
#include <ostream>

namespace dependency {
using namespace dmf;

// Read completed plans once, before feedback changes positions or removes tasks.
struct Snapshot {
    std::ostream& out;
    int run;
    int last = 0, calls = 0, special = 0, commands = 0, waits = 0;
    int inheritances = 0, backtracks = 0;
    int firstStep = 1;
    std::ostream* paths = nullptr;
    std::ostream* searches = nullptr;

    void capture(const Router& router, int step) {
        if (step < firstStep || last == step) return;
        last = step;
        ++calls;
        if (!router.usedPibtLastStep()) {
            ++special;
            return;
        }
        inheritances += router.pibtLastStep().inheritances;
        if (searches) StallObserver::logSearches(router,*searches,run,step);
        backtracks += router.pibtLastStep().backtracks;
        const auto& moves = StallObserver::planned(router);
        const auto& live = StallObserver::liveTasks(router);
        const auto& past = StallObserver::previous(router);
        std::map<int,Point> targets;
        int held = 0;
        for (const auto& move : moves) {
            targets.emplace(move.droplet, move.to);
            if (move.from == move.to) ++held;
        }
        commands += static_cast<int>(moves.size());
        waits += held;
        for (const auto& [id,p] : StallObserver::positions(router)) {
            const Point old = past.count(id) ? past.at(id) : p;
            const Point to = targets.count(id) ? targets.at(id) : p;
            const Point goal = live.count(id) ? live.at(id).target : Point{-1,-1};
            const bool waiting = targets.count(id) && p == to;
            if (waiting && paths) {
                const auto path=StallObserver::frozenDetour(router,id);
                *paths<<run<<','<<id<<','<<path.size()<<','<<p.x<<'/'<<p.y;
                for (auto it=path.rbegin();it!=path.rend();++it) *paths<<' '<<it->x<<'/'<<it->y;
                *paths<<'\n';
            }
            out << run << ',' << step << ',' << id << ',' << p.x << ',' << p.y << ','
                << old.x << ',' << old.y << ',' << to.x << ',' << to.y << ','
                << goal.x << ',' << goal.y << ',' << waiting;
            if (waiting) {
                for (Point q : {p, Point{p.x+1,p.y}, Point{p.x,p.y+1},
                                Point{p.x-1,p.y}, Point{p.x,p.y-1}})
                    out << ',' << StallObserver::candidateCost(router,id,q);
            } else {
                out << ",,,,,";
            }
            out << '\n';
        }
    }
};
} // namespace dependency
