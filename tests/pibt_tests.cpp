#include "dmf/router.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {

void check(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

void priorityInheritanceAndBacktracking() {
    const dmf::DropletGeometry point_agents(1, 1);
    const std::vector<dmf::PibtAgent> chain{
        {1, {0, 0}, {{{1, 0}, 2}, {{0, 0}, 0}}},
        {2, {1, 0}, {{{2, 0}, 3}, {{1, 0}, 0}}},
        {3, {2, 0}, {{{3, 0}, 0}, {{2, 0}, 0}}},
    };
    const auto inherited = dmf::assignPibtStep(chain, point_agents);
    check(inherited.complete && inherited.stats.inheritances == 2 &&
              inherited.stats.backtracks == 0 &&
              inherited.destinations == std::vector<dmf::Point>{{1, 0}, {2, 0}, {3, 0}},
          "the point-agent priority chain did not move together");

    auto blocked = chain;
    blocked.back().candidates.erase(blocked.back().candidates.begin());
    const auto fallback = dmf::assignPibtStep(blocked, point_agents);
    check(fallback.complete && fallback.stats.inheritances > 0 && fallback.stats.backtracks > 0 &&
              fallback.destinations == std::vector<dmf::Point>{{0, 0}, {1, 0}, {2, 0}},
          "backtracking did not release tentative point-agent reservations");
}

void currentAndPreviousAreHardConstraints() {
    dmf::DropletPositions positions{{1, {0, 0}}, {2, {2, 0}}};
    dmf::Router router(5, 1, positions, 2, dmf::CostFieldMode::WaitForLatest, 1,
                       dmf::PairRecoveryMode::EarlyWithRetry, dmf::RoutingMode::Pibt);
    router.addTasks({{1, 1, {1, 0}, 0}, {2, 2, {4, 0}, 0}});
    for (const auto* reason : {"near_current", "near_previous", ""}) {
        dmf::RouteDecisionTrace trace{1};
        const auto commands = router.planStep(&trace);
        const auto candidate = std::find_if(trace.candidates.begin(), trace.candidates.end(),
                                            [](const auto& c) { return c.point == dmf::Point{1, 0}; });
        check(router.usedPibtLastStep() && candidate != trace.candidates.end() &&
                  candidate->rejection == reason,
              "PIBT did not apply the expected fluidic clearance");
        check(router.pibtLastStep().inheritances == 0 && router.pibtLastStep().backtracks == 0,
              "a fluidic hard blockage entered the priority recursion");
        std::vector<dmf::MoveFeedback> feedback;
        for (const auto& command : commands) feedback.push_back({command.droplet, command.to});
        router.applyFeedback(feedback);
    }
    check(!router.hasTasks(), "PIBT did not resume after historical clearance opened");
}

}  // namespace

int main() {
    try {
        priorityInheritanceAndBacktracking();
        currentAndPreviousAreHardConstraints();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
