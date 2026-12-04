#include "dmf/router.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename ExpectedError, typename Action>
void rejects(Action action, const std::string& message) {
    try {
        action();
    } catch (const ExpectedError&) {
        return;
    }
    throw std::runtime_error(message);
}

std::vector<dmf::RouteArrival> advanceAsCommanded(dmf::Router& router) {
    std::vector<dmf::MoveFeedback> feedback;
    for (const auto& command : router.planStep()) {
        feedback.push_back({command.droplet, command.to});
    }
    return router.applyFeedback(feedback);
}

int distance(dmf::Point left, dmf::Point right) {
    return std::max(std::abs(left.x - right.x), std::abs(left.y - right.y));
}

void cachedFieldAndMovementFailure() {
    dmf::DropletPositions positions{{1, {0, 4}}};
    dmf::Router router(9, 9, positions);
    check(router.addTasks({{1, 1, {6, 4}, 1}}).empty(),
          "routing task arrived before movement");
    const auto first = router.planStep();
    check(first.size() == 1 && first[0].to == dmf::Point{1, 4},
          "single droplet did not follow the shortest route");
    router.applyFeedback({{1, first[0].from}});  // Electrode failed to move the droplet.
    check(positions.at(1) == dmf::Point{0, 4}, "failed move changed actual position");

    int steps = 0;
    while (router.hasTasks() && steps++ < 12) {
        router.setBlockages({});
        advanceAsCommanded(router);
    }
    check(!router.hasTasks() && positions.at(1) == dmf::Point{6, 4},
          "droplet did not recover after movement failure");
    check(router.costFieldBuilds() == 1,
          "unchanged blockage caused a BFS rebuild on every step");
}

void changedBlockageRebuildsOnlyWhenNeeded() {
    dmf::DropletPositions positions{{1, {0, 4}}};
    dmf::Router router(9, 9, positions);
    router.addTasks({{1, 1, {8, 4}, 1}});
    advanceAsCommanded(router);
    check(router.costFieldBuilds() == 1, "initial cost field was not built");

    const dmf::VirtualModule blocker{1, {3, 3}, 3};
    router.setBlockages({blocker});
    router.waitForCostFieldUpdates();
    int steps = 0;
    while (router.hasTasks() && steps++ < 24) {
        router.setBlockages({blocker});
        const auto commands = router.planStep();
        check(commands.size() == 1, "routing task disappeared near a blockage");
        const auto point = commands[0].to;
        check(!(point.x >= 3 && point.x <= 5 && point.y >= 3 && point.y <= 5),
              "router entered a newly blocked module");
        router.applyFeedback({{1, point}});
    }
    check(!router.hasTasks(), "router did not detour around the module");
    check(router.costFieldBuilds() == 2,
          "unchanged blockage caused repeated cost-field rebuilds");

    router.setBlockages({});
    router.addTasks({{2, 1, {0, 4}, 1}});
    advanceAsCommanded(router);
    check(router.costFieldBuilds() == 3,
          "clearing a blockage did not refresh the cost field");
}

void opposingDropletsKeepTheirDistance() {
    dmf::DropletPositions positions{{1, {1, 4}}, {2, {7, 4}}};
    dmf::Router router(9, 9, positions);
    router.addTasks({{1, 1, {7, 4}, 1}, {2, 2, {1, 4}, 2}});
    int steps = 0;
    while (router.hasTasks() && steps++ < 80) {
        const auto before = positions;
        advanceAsCommanded(router);
        check(distance(positions.at(1), positions.at(2)) >= 2 &&
                  distance(positions.at(1), before.at(2)) >= 2 &&
                  distance(positions.at(2), before.at(1)) >= 2,
              "droplets violated current or previous-step separation");
    }
    check(!router.hasTasks() && positions.at(1) == dmf::Point{7, 4} &&
              positions.at(2) == dmf::Point{1, 4},
          "opposing droplets did not pass each other");
}

void recoversFromTwoDropletCycle() {
    dmf::DropletPositions positions{{1, {2, 3}}, {2, {0, 2}}};
    dmf::Router router(5, 5, positions, 2, dmf::CostFieldMode::WaitForLatest);
    router.addTasks({{1, 1, {1, 2}, 1}, {2, 2, {3, 2}, 2}});
    auto previous = positions;
    for (int step = 0; step < 20 && router.hasTasks(); ++step) {
        const auto current = positions;
        advanceAsCommanded(router);
        check(distance(positions.at(1), positions.at(2)) >= 2 &&
                  distance(positions.at(1), current.at(2)) >= 2 &&
                  distance(positions.at(2), current.at(1)) >= 2 &&
                  distance(positions.at(1), previous.at(2)) >= 2 &&
                  distance(positions.at(2), previous.at(1)) >= 2,
              "cycle recovery broke separation");
        previous = current;
    }
    check(!router.hasTasks() && positions.at(1) == dmf::Point{1, 2} &&
              positions.at(2) == dmf::Point{3, 2},
          "solvable two-droplet cycle did not finish within 20 steps");
}

void invalidFeedbackLeavesStateUnchanged() {
    dmf::DropletPositions positions{{1, {0, 4}}};
    dmf::Router router(9, 9, positions);
    router.addTasks({{1, 1, {4, 4}, 1}});
    const auto command = router.planStep().at(0);
    rejects<std::invalid_argument>([&] { router.applyFeedback({{1, {8, 8}}}); },
                                   "teleporting feedback was accepted");
    check(positions.at(1) == dmf::Point{0, 4},
          "invalid feedback mutated the actual position");
    router.applyFeedback({{1, command.to}});
    check(positions.at(1) == command.to,
          "valid feedback was not accepted after invalid feedback");
}

void sharedTargetReusesOneField() {
    dmf::DropletPositions positions{{1, {0, 0}}, {2, {0, 4}}};
    dmf::Router router(9, 9, positions);
    router.addTasks({{1, 1, {8, 2}, 1}, {2, 2, {8, 2}, 2}});
    router.planStep();
    check(router.costFieldBuilds() == 1,
          "droplets with the same target built duplicate BFS fields");
}

void terminalPlanningKeepsAnAlreadyArrivedDropletUntilConsumed() {
    const dmf::Point port{8, 4};
    const dmf::Point second_start{6, 4};
    dmf::DropletPositions positions{{1, port}, {2, second_start}};
    dmf::Router router(9, 9, positions);
    const std::vector<dmf::RoutingTask> tasks{{1, 1, port, 0}, {2, 2, port, 0}};
    const auto plan = router.planTerminalBatch(tasks);
    check(!router.hasTasks() && positions.at(1) == port && positions.at(2) == second_start,
          "batch planning changed the live state");
    check(plan.size() > 2, "batch plan ignored terminal occupancy");
    const auto initial_arrivals = router.addTasks(tasks);
    check(initial_arrivals.size() == 1 && initial_arrivals[0].droplet == 1,
          "droplet already at the port should be available immediately");

    for (std::size_t i = 0; i < plan.size(); ++i) {
        router.replayTerminalStep(plan[i]);
        const auto arrivals = router.applyFeedback({{2, plan[i].at(0).to}});
        if (i == 1) positions.erase(1);
        if (i + 1 != plan.size()) check(arrivals.empty(), "second droplet arrived too soon");
        else check(arrivals.size() == 1 && arrivals.front().droplet == 2,
                   "second droplet did not reach the released port");
    }
    check(!router.hasTasks() && positions.at(2) == port, "terminal replay did not finish");
}

void largeDropletRoutesWithItsWholeFootprint(int side) {
    constexpr int width = 9;
    constexpr int height = 7;
    const dmf::Point target{width - side, 2};
    const dmf::Point obstacle{4, 3};
    dmf::DropletPositions positions{{1, {0, 2}}};
    dmf::Router router(width, height, positions, 2, dmf::CostFieldMode::WaitForLatest, side);
    rejects<std::invalid_argument>([&] { router.addTasks({{1, 1, {target.x + 1, 2}, 0}}); },
                                  "router accepted a footprint extending past the board");
    router.setBlockages({{1, obstacle, 1}, {2, {width - 1, height - 1}, 1}});
    router.addTasks({{1, 1, target, 0}});
    int steps = 0;
    while (router.hasTasks() && steps < 20) {
        advanceAsCommanded(router);
        ++steps;
        const auto point = positions.at(1);
        check(point.x >= 0 && point.x + side <= width &&
              point.y >= 0 && point.y + side <= height,
              "large droplet moved outside the board");
        check(obstacle.x < point.x || obstacle.x >= point.x + side ||
              obstacle.y < point.y || obstacle.y >= point.y + side,
              "large droplet clipped the obstacle with a non-anchor cell");
    }
    check(!router.hasTasks() && positions.at(1) == target && steps > target.x,
          "large droplet did not finish its detour");
}

void largeDropletsRequireClearanceAndCanUseTerminalPlans(int side) {
    constexpr int width = 9;
    const int clearance = side + 1;
    dmf::DropletPositions too_close{{1, {0, 0}}, {2, {side, 0}}};
    rejects<std::invalid_argument>(
        [&] { dmf::Router router(width, 7, too_close, 2, dmf::CostFieldMode::WaitForLatest, side); },
        "touching large droplets were accepted");

    const dmf::Point port{width - side, 2};
    dmf::DropletPositions positions{{1, port}, {2, {port.x - clearance, 2}}};
    dmf::Router router(width, 7, positions, 2, dmf::CostFieldMode::WaitForLatest, side);
    const auto plan = router.planTerminalBatch({{1, 1, port, 0}, {2, 2, port, 0}});
    check(!plan.empty() && distance(plan.front().at(0).to, port) >= clearance &&
              plan.back().at(0).to == port,
          "large-droplet terminal plan disregarded clearance or the edge port");
}

}  // namespace

int main() {
    try {
        cachedFieldAndMovementFailure();
        changedBlockageRebuildsOnlyWhenNeeded();
        opposingDropletsKeepTheirDistance();
        recoversFromTwoDropletCycle();
        invalidFeedbackLeavesStateUnchanged();
        sharedTargetReusesOneField();
        terminalPlanningKeepsAnAlreadyArrivedDropletUntilConsumed();
        for (const int side : {2, 3}) {
            largeDropletRoutesWithItsWholeFootprint(side);
            largeDropletsRequireClearanceAndCanUseTerminalPlans(side);
        }
        std::cout << "router tests: passed\n";
    } catch (const std::exception& error) {
        std::cerr << "router tests: " << error.what() << '\n';
        return 1;
    }
}
