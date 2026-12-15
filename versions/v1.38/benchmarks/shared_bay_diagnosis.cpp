#include "dmf/router.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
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

#ifndef DMF_PASSING_BAY_ORIGINAL
using Positions = std::array<dmf::Point, 3>;

struct Sample {
    Positions planned;
    Positions actual;
    long long decision_ns;
    std::optional<dmf::ParkedYieldSearchTrace> search;
    bool failed;
};

Positions snapshot(const dmf::DropletPositions& positions) {
    return {positions.at(1), positions.at(2), positions.at(3)};
}

std::vector<Sample> runAutomatic(std::string_view scenario) {
    dmf::DropletPositions positions{{1, {2, 3}}, {2, {4, 3}}, {3, c_home}};
    dmf::Router router(7, 4, positions, 2, dmf::CostFieldMode::WaitForLatest, 1,
                       dmf::PairRecoveryMode::EarlyWithRetry);
    router.setBlockages(blockedCells());
    router.addTasks({{1, 1, a_goal, 0}, {2, 2, b_goal, 0}});
    if (scenario != "fixed") router.allowParkedYield(3);

    std::vector<Sample> samples{{snapshot(positions), snapshot(positions), 0, std::nullopt, false}};
    samples.reserve(step_limit + 1);
    bool injected_failure = false;
    while (router.hasTasks() && samples.size() <= step_limit) {
        const auto began = std::chrono::steady_clock::now();
        const auto commands = router.planStep();
        const auto decision_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - began).count();
        auto planned = snapshot(positions);
        std::vector<dmf::MoveFeedback> feedback;
        bool failed = false;
        for (const auto& move : commands) {
            planned.at(move.droplet - 1) = move.to;
            const bool fail_this_move = scenario == "return_fault" && !injected_failure &&
                move.droplet == 3 && move.from == c_refuge && move.to == dmf::Point{5, 1};
            feedback.push_back({move.droplet, fail_this_move ? move.from : move.to});
            failed = failed || fail_this_move;
        }
        injected_failure = injected_failure || failed;
        for (const auto& arrival : router.applyFeedback(feedback)) {
            if (arrival.droplet == 3) throw std::logic_error("temporary yield reported a task arrival");
        }
        samples.push_back({planned, snapshot(positions), decision_ns, router.parkedYieldSearch(), failed});
    }
    if (scenario == "return_fault" && !injected_failure) {
        throw std::logic_error("designated return fault did not occur");
    }
    return samples;
}

void writeSample(int repeat, std::string_view scenario, std::size_t step, const Sample& sample) {
    std::cout << repeat << ',' << scenario << ',' << step;
    for (const auto point : sample.actual) std::cout << ',' << point.x << ',' << point.y;
    for (const auto point : sample.planned) std::cout << ',' << point.x << ',' << point.y;
    std::cout << ',' << sample.failed << ',' << sample.decision_ns << ',';
    if (sample.search) {
        const auto& search = *sample.search;
        std::cout << search.parked << ',' << search.blocked << ',' << search.candidate.x << ','
                  << search.candidate.y << ',' << search.states << ',' << search.nanoseconds << ','
                  << search.outcome;
    } else {
        std::cout << ",,,,,,";
    }
    std::cout << '\n';
}

void runAutomaticExperiment(int repeats, bool include_fault) {
    std::cout << "repeat,scenario,step,a_x,a_y,b_x,b_y,c_x,c_y,"
                 "a_plan_x,a_plan_y,b_plan_x,b_plan_y,c_plan_x,c_plan_y,failed,decision_ns,"
                 "parked,blocked,candidate_x,candidate_y,states,search_ns,outcome\n";
    for (int repeat = 0; repeat < repeats; ++repeat) {
        for (int index = 0; index < 2; ++index) {
            const auto scenario = (repeat + index) % 2 == 0 ? "automatic" : "fixed";
            const auto samples = runAutomatic(scenario);
            for (std::size_t step = 0; step < samples.size(); ++step) {
                writeSample(repeat, scenario, step, samples[step]);
            }
        }
    }
    if (include_fault) {
        const auto samples = runAutomatic("return_fault");
        for (std::size_t step = 0; step < samples.size(); ++step) {
            writeSample(0, "return_fault", step, samples[step]);
        }
    }
}
#endif

}  // namespace

int main(int argc, char** argv) {
#ifndef DMF_PASSING_BAY_ORIGINAL
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--automatic") {
            runAutomaticExperiment(1, true);
            return std::cout ? 0 : 1;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--timings") {
            const std::string_view argument = argv[2];
            int repeats = 0;
            const auto parsed = std::from_chars(argument.data(), argument.data() + argument.size(), repeats);
            if (parsed.ec != std::errc{} || parsed.ptr != argument.data() + argument.size() || repeats < 1) {
                throw std::invalid_argument("repetitions must be a positive integer");
            }
            runAutomaticExperiment(repeats, false);
            return std::cout ? 0 : 1;
        }
        if (argc != 1) throw std::invalid_argument("usage: shared bay diagnosis [--automatic | --timings N]");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
#else
    (void)argc;
    (void)argv;
#endif
    std::cout << "router,scenario,step,a_x,a_y,b_x,b_y,c_x,c_y,c_task,b_action,pair_failures,b_candidates\n";
    replay("parked");
    replay("guided");
    return std::cout ? 0 : 1;
}
