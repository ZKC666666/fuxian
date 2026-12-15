#include "dmf/pibt.hpp"

#include <functional>
#include <map>
#include <optional>

namespace dmf {

PibtAssignment assignPibtStep(const std::vector<PibtAgent>& agents, const DropletGeometry& geometry) {
    PibtAssignment result;
    std::vector<std::optional<Point>> reserved(agents.size());
    std::map<DropletId, std::size_t> owners;
    for (std::size_t i = 0; i < agents.size(); ++i) owners.emplace(agents[i].droplet, i);

    const auto conflicts = [&](std::size_t agent, Point destination) {
        for (std::size_t other = 0; other < agents.size(); ++other) {
            if (!reserved[other]) continue;
            if (!geometry.separated(destination, *reserved[other]) ||
                (destination == agents[other].current && *reserved[other] == agents[agent].current)) {
                return true;
            }
        }
        return false;
    };

    const std::function<bool(std::size_t)> assign = [&](std::size_t agent) {
        for (const auto& candidate : agents[agent].candidates) {
            if (conflicts(agent, candidate.destination)) continue;
            const auto occupied = owners.find(candidate.occupant);
            if (candidate.occupant != 0 && occupied == owners.end()) continue;
            reserved[agent] = candidate.destination;
            if (occupied == owners.end() || reserved[occupied->second]) return true;

            ++result.stats.inheritances;
            if (assign(occupied->second)) return true;
            reserved[agent].reset();
            ++result.stats.backtracks;
        }
        return false;
    };

    for (std::size_t i = 0; i < agents.size(); ++i) {
        if (!reserved[i] && !assign(i)) return result;
    }
    result.destinations.reserve(agents.size());
    for (const auto& destination : reserved) result.destinations.push_back(*destination);
    result.complete = true;
    return result;
}

}  // namespace dmf
