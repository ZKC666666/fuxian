#pragma once

#include "dmf/routing_task.hpp"

#include <vector>

namespace dmf {

struct PibtCandidate {
    Point destination;
    DropletId occupant;  // 0 denotes an empty cell or the requesting droplet.
};

struct PibtAgent {
    DropletId droplet;
    Point current;
    std::vector<PibtCandidate> candidates;
};

struct PibtStepStats {
    int inheritances = 0;
    int backtracks = 0;
};

struct PibtAssignment {
    bool complete = false;
    std::vector<Point> destinations;
    PibtStepStats stats;
};

// Agents and their candidates are supplied in priority and preference order.
// The caller filters physical constraints before submitting candidates.
PibtAssignment assignPibtStep(const std::vector<PibtAgent>& agents, const DropletGeometry& geometry);

}  // namespace dmf
