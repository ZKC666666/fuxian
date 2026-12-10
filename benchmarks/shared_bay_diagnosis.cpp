#include "dmf/router.hpp"

#include <iostream>
#include <string_view>
#include <vector>

namespace {

constexpr dmf::Point a_goal{6, 3};
constexpr dmf::Point b_goal{0, 3};
constexpr dmf::Point c_home{4, 1};
constexpr dmf::Point c_refuge{6, 1};
constexpr int step_limit = 50;

#ifdef DMF_PASSING_BAY_ORIGINAL
constexpr std::string_view version = "v1.32";
#else
constexpr std::string_view version = "v1.34_early_retry";
#endif

std::vector<dmf::VirtualModule> blockedCells() {
    std::vector<dmf::VirtualModule> blocked;
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 7; ++x) {
            const bool refuge = y == 1 && x >= 4;
            const bool entry = y == 2 && x == 4;
            if (!refuge && !entry) blocked.push_back({y * 7 + x + 1, {x, y}, 1});
        }
    }
    return blocked;
}

void writePositions(const dmf::DropletPositions& positions) {
    for (const auto& [id, point] : positions) {
        (void)id;
        std::cout << ',' << point.x << ',' << point.y;
    }
}

void writeStep(std::string_view scenario, int step, const dmf::DropletPositions& positions,
               std::string_view c_task, const dmf::RouteDecisionTrace& trace, const dmf::Router& router) {
    std::cout << version << ',' << scenario << ',' << step;
    writePositions(positions);
    std::cout << ',' << c_task << ',' << trace.action << ',' << router.pairRecoveryFailures() << ',';
    for (const auto& candidate : trace.candidates) {
        std::cout << candidate.point.x << ':' << candidate.point.y << '=';
        if (candidate.rejection.empty()) {
            std::cout << candidate.cost;
        } else {
            std::cout << candidate.rejection;
        }
        std::cout << '|';
    }
    std::cout << '\n';
}

void replay(std::string_view scenario) {
    const bool guided = scenario == "guided";
    dmf::DropletPositions positions{{1, {2, 3}}, {2, {4, 3}}, {3, c_home}};
#ifdef DMF_PASSING_BAY_ORIGINAL
    dmf::Router router(7, 4, positions, 2, dmf::CostFieldMode::WaitForLatest);
#else
    dmf::Router router(7, 4, positions, 2, dmf::CostFieldMode::WaitForLatest, 1,
                       dmf::PairRecoveryMode::EarlyWithRetry);
#endif
    router.setBlockages(blockedCells());
    router.addTasks({{1, 1, a_goal, 0}, {2, 2, b_goal, 0},
                     {3, 3, guided ? c_refuge : c_home, 0}});
    writeStep(scenario, 0, positions, guided ? "yield" : "parked", {}, router);

    bool return_assigned = false;
    for (int step = 1; step <= step_limit; ++step) {
        std::string_view c_task;
        if (guided && !return_assigned && positions.at(1) == a_goal && positions.at(2) == b_goal &&
            positions.at(3) == c_refuge) {
            router.addTasks({{4, 3, c_home, 0}});
            return_assigned = true;
            c_task = "return";
        }
        if (!router.hasTasks()) break;
        dmf::RouteDecisionTrace trace{2};
        const auto commands = router.planStep(&trace);
        std::vector<dmf::MoveFeedback> feedback;
        feedback.reserve(commands.size());
        for (const auto& move : commands) feedback.push_back({move.droplet, move.to});
        router.applyFeedback(feedback);
        writeStep(scenario, step, positions, c_task, trace, router);
    }
}

}  // namespace

int main() {
    std::cout << "router,scenario,step,a_x,a_y,b_x,b_y,c_x,c_y,c_task,b_action,pair_failures,b_candidates\n";
    replay("parked");
    replay("guided");
    return std::cout ? 0 : 1;
}
