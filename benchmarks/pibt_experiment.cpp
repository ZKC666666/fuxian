#include "dmf/router.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using dmf::Point;
using Positions = std::array<Point, 3>;
using Clock = std::chrono::steady_clock;

struct Scenario {
    std::string_view name;
    int main_row;
    bool fault = false;
    bool parked_yield = false;
    bool guided = false;
};

constexpr std::array<Scenario, 5> scenarios{{
    {"two_normal", 2},
    {"two_fault", 2, true},
    {"three_fixed", 3},
    {"three_automatic", 3, false, true},
    {"three_guided", 3, false, false, true},
}};
constexpr Point c_home{4, 1};
constexpr Point c_refuge{6, 1};
constexpr int step_limit = 50;

#ifdef DMF_PIBT_REFERENCE
constexpr std::string_view version = "v1.36";
#else
constexpr std::string_view version = "v1.38_cross_step";
#endif

struct Step {
    Positions planned;
    Positions actual;
    bool failure = false;
    long long decision_ns = 0;
    int inheritances = 0;
    int backtracks = 0;
    std::string_view action{};
    std::string candidates{};
    int pair_requests = 0;
    int parked_requests = 0;
    int expansions = 0;
    bool search_paused = false;
    std::string_view cross_event{};
};

std::vector<dmf::VirtualModule> blockedCells(Scenario scenario) {
    const bool shared = scenario.main_row == 3;
    std::vector<dmf::VirtualModule> blocked;
    for (int y = 0; y < scenario.main_row; ++y) {
        for (int x = 0; x < 7; ++x) {
            const bool bay = shared ? (y == 1 && x >= 4) || (y == 2 && x == 4) : x == 4;
            if (!bay) blocked.push_back({y * 7 + x + 1, {x, y}, 1});
        }
    }
    return blocked;
}

Positions snapshot(const dmf::DropletPositions& positions) {
    const auto c = positions.find(3);
    return {positions.at(1), positions.at(2), c == positions.end() ? Point{-1, -1} : c->second};
}

std::string describeCandidates(const dmf::RouteDecisionTrace& trace) {
    std::string text;
    for (const auto& candidate : trace.candidates) {
        text += std::to_string(candidate.point.x) + ":" + std::to_string(candidate.point.y) + "=";
        if (candidate.rejection.empty()) text += std::to_string(candidate.cost);
        else text += candidate.rejection;
        text += '|';
    }
    return text;
}

std::vector<Step> replay(Scenario scenario, dmf::RouteDecisionTrace* trace) {
    const Point a_goal{6, scenario.main_row};
    const Point b_goal{0, scenario.main_row};
    dmf::DropletPositions positions{{1, {2, scenario.main_row}}, {2, {4, scenario.main_row}}};
    if (scenario.main_row == 3) positions.emplace(3, c_home);
#ifdef DMF_PIBT_REFERENCE
    dmf::Router router(7, scenario.main_row + 1, positions, 2, dmf::CostFieldMode::WaitForLatest,
                       1, dmf::PairRecoveryMode::EarlyWithRetry);
#else
    dmf::Router router(7, scenario.main_row + 1, positions, 2, dmf::CostFieldMode::WaitForLatest,
                       1, dmf::PairRecoveryMode::EarlyWithRetry, dmf::RoutingMode::PibtCrossStep);
#endif
    router.setBlockages(blockedCells(scenario));
    std::vector<dmf::RoutingTask> tasks{{1, 1, a_goal, 0}, {2, 2, b_goal, 0}};
    if (scenario.guided) tasks.push_back({3, 3, c_refuge, 0});
    router.addTasks(tasks);
    if (scenario.parked_yield) router.allowParkedYield(3);

    std::vector<Step> steps{{snapshot(positions), snapshot(positions)}};
    steps.reserve(step_limit + 1);
    bool injected_failure = false;
    bool return_assigned = false;
    for (int step = 1; step <= step_limit; ++step) {
        if (scenario.guided && !return_assigned && positions.at(1) == a_goal &&
            positions.at(2) == b_goal && positions.at(3) == c_refuge) {
            router.addTasks({{4, 3, c_home, 0}});
            return_assigned = true;
        }
        if (!router.hasTasks()) break;
        const auto began = Clock::now();
        const auto commands = router.planStep(trace);
        const auto decision_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now() - began).count();
        Step record{snapshot(positions), {}, false, decision_ns};
#ifndef DMF_PIBT_REFERENCE
        if (!router.usedPibtLastStep()) throw std::logic_error("benchmark fell back to the cost-field router");
        record.inheritances = router.pibtLastStep().inheritances;
        record.backtracks = router.pibtLastStep().backtracks;
        const auto& cross = router.crossStepLast();
        record.pair_requests = cross.pair_requests;
        record.parked_requests = cross.parked_requests;
        record.expansions = cross.expansions;
        record.search_paused = cross.paused;
        record.cross_event = cross.event;
#endif
        if (trace) {
            record.action = trace->action;
            record.candidates = describeCandidates(*trace);
        }
        std::vector<dmf::MoveFeedback> feedback;
        feedback.reserve(commands.size());
        for (const auto& move : commands) {
            record.planned.at(move.droplet - 1) = move.to;
            const bool fail_this = scenario.fault && !injected_failure && move.droplet == 2 &&
                                   move.from == Point{4, 1} && move.to == Point{4, 0};
            feedback.push_back({move.droplet, fail_this ? move.from : move.to});
            record.failure = record.failure || fail_this;
        }
        injected_failure = injected_failure || record.failure;
        router.applyFeedback(feedback);
        record.actual = snapshot(positions);
        steps.push_back(std::move(record));
    }
    return steps;
}

void writeRun(int repeat, Scenario scenario, const std::vector<Step>& steps) {
    for (std::size_t step = 0; step < steps.size(); ++step) {
        const auto& row = steps[step];
        std::cout << version << ',' << scenario.name << ',' << repeat << ',' << step;
        for (const auto point : row.actual) std::cout << ',' << point.x << ',' << point.y;
        for (const auto point : row.planned) std::cout << ',' << point.x << ',' << point.y;
        std::cout << ',' << row.failure << ',' << row.decision_ns << ',' << row.inheritances << ','
                  << row.backtracks << ',' << row.action << ',' << row.candidates << ','
                  << row.pair_requests << ',' << row.parked_requests << ',' << row.expansions << ','
                  << row.search_paused << ',' << row.cross_event << '\n';
    }
}

void runExperiment(int repeats, dmf::RouteDecisionTrace* trace, std::size_t count = scenarios.size()) {
    std::cout << "router,scenario,repeat,step,a_x,a_y,b_x,b_y,c_x,c_y,"
                 "a_plan_x,a_plan_y,b_plan_x,b_plan_y,c_plan_x,c_plan_y,failed,decision_ns,"
                 "inheritances,backtracks,b_action,b_candidates,pair_requests,parked_requests,"
                 "expansions,search_paused,cross_event\n";
    for (int repeat = 0; repeat < repeats; ++repeat) {
        for (std::size_t i = 0; i < count; ++i) {
            const auto scenario = scenarios[(i + static_cast<std::size_t>(repeat)) % count];
            writeRun(repeat, scenario, replay(scenario, trace));
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view verb = argc > 1 ? argv[1] : "--trace";
        if (argc == 2 && verb == "--two") {
            dmf::RouteDecisionTrace trace{2};
            runExperiment(1, &trace, 2);
            return std::cout ? 0 : 1;
        }
        if (argc <= 2 && verb == "--trace") {
            dmf::RouteDecisionTrace trace{2};
            runExperiment(1, &trace);
            return std::cout ? 0 : 1;
        }
        if (argc == 3 && verb == "--timings") {
            const std::string_view argument = argv[2];
            int repeats = 0;
            const auto parsed = std::from_chars(argument.data(), argument.data() + argument.size(), repeats);
            if (parsed.ec != std::errc{} || parsed.ptr != argument.data() + argument.size() || repeats < 1) {
                throw std::invalid_argument("repetitions must be a positive integer");
            }
            runExperiment(repeats, nullptr);
            return std::cout ? 0 : 1;
        }
        throw std::invalid_argument("usage: PIBT experiment [--trace | --two | --timings N]");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
