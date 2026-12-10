#include "dmf/router.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Positions = std::array<dmf::Point, 2>;

constexpr dmf::Point right_goal{6, 2};
constexpr dmf::Point left_goal{0, 2};
constexpr int step_limit = 50;

struct Mode {
    std::string_view name;
#ifndef DMF_PASSING_BAY_ORIGINAL
    dmf::PairRecoveryMode recovery;
#endif
};

#ifdef DMF_PASSING_BAY_ORIGINAL
constexpr std::array<Mode, 1> modes{{{"baseline"}}};
#else
constexpr std::array<Mode, 3> modes{{
    {"baseline", dmf::PairRecoveryMode::OnRepetition},
    {"early", dmf::PairRecoveryMode::Early},
    {"early_retry", dmf::PairRecoveryMode::EarlyWithRetry},
}};
#endif

struct Scenario {
    std::string_view name;
    int deep_entry_failures;
};

constexpr std::array<Scenario, 2> scenarios{{{"normal", 0}, {"failed_entry", 1}}};

struct Sample {
    Positions planned;
    Positions actual;
    std::string_view action;
    int searches;
    int failed_searches;
    bool move_failed;
    long long decision_ns;
    long long feedback_ns;
};

std::vector<dmf::VirtualModule> blockedCells() {
    std::vector<dmf::VirtualModule> cells;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 7; ++x) {
            if (x != 4) cells.push_back({y * 7 + x + 1, {x, y}, 1});
        }
    }
    return cells;
}

Positions snapshot(const dmf::DropletPositions& positions) {
    return {positions.at(1), positions.at(2)};
}

long long elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

std::vector<Sample> run(Mode mode, Scenario scenario, dmf::RouteDecisionTrace* trace) {
    dmf::DropletPositions positions{{1, {2, 2}}, {2, {4, 2}}};
#ifdef DMF_PASSING_BAY_ORIGINAL
    (void)mode;
    dmf::Router router(7, 3, positions, 2, dmf::CostFieldMode::WaitForLatest);
#else
    dmf::Router router(7, 3, positions, 2, dmf::CostFieldMode::WaitForLatest, 1, mode.recovery);
#endif
    router.setBlockages(blockedCells());
    router.addTasks({{1, 1, right_goal, 0}, {2, 2, left_goal, 0}});
    std::vector<Sample> samples;
    samples.reserve(step_limit + 1);
    samples.push_back({snapshot(positions), snapshot(positions), {}, 0, 0, false, 0, 0});
    int failures_remaining = scenario.deep_entry_failures;
    while (router.hasTasks() && samples.size() <= step_limit) {
        const auto decision_start = Clock::now();
        const auto commands = router.planStep(trace);
        const auto decision_ns = elapsed(decision_start);

        auto planned = snapshot(positions);
        bool move_failed = false;
        std::vector<dmf::MoveFeedback> feedback;
        feedback.reserve(commands.size());
        for (const auto& command : commands) {
            planned.at(command.droplet - 1) = command.to;
            const bool fails = failures_remaining > 0 && command.droplet == 2 &&
                               command.from == dmf::Point{4, 1} && command.to == dmf::Point{4, 0};
            if (fails) {
                --failures_remaining;
                move_failed = true;
            }
            feedback.push_back({command.droplet, fails ? command.from : command.to});
        }

        const auto feedback_start = Clock::now();
        router.applyFeedback(feedback);
        const auto feedback_ns = elapsed(feedback_start);
        samples.push_back({planned, snapshot(positions), trace ? trace->action : std::string_view{},
                           router.detourSearches(), router.pairRecoveryFailures(), move_failed,
                           decision_ns, feedback_ns});
    }
    if (router.hasTasks() || snapshot(positions) != Positions{right_goal, left_goal}) {
        throw std::runtime_error("passing bay did not finish in 50 steps");
    }
    if (failures_remaining != 0) throw std::runtime_error("designated failure did not occur");
    return samples;
}

void writePositions(Positions positions) {
    for (const auto point : positions) std::cout << ',' << point.x << ',' << point.y;
}

void writeRun(int repeat, Mode mode, Scenario scenario, const std::vector<Sample>& samples) {
    for (std::size_t step = 0; step < samples.size(); ++step) {
        const auto& sample = samples[step];
        std::cout << repeat << ',' << mode.name << ',' << scenario.name << ',' << step;
        writePositions(sample.actual);
        writePositions(sample.planned);
        std::cout << ',' << sample.action << ',' << sample.searches << ',' << sample.failed_searches
                  << ',' << sample.move_failed << ',' << sample.decision_ns << ',' << sample.feedback_ns << '\n';
    }
}

#ifndef DMF_PASSING_BAY_ORIGINAL
void selfCheck() {
    dmf::RouteDecisionTrace trace{2};
    const auto normal = run(modes[1], scenarios[0], &trace);
    if (normal[1].action != "pair_recovery") throw std::logic_error("early search did not start");
    const auto failed_twice = run(modes[2], {"fail_twice", 2}, &trace);
    bool retried_once = false;
    for (std::size_t step = 1; step < failed_twice.size(); ++step) {
        if (failed_twice[step].action != "pair_retry") continue;
        if (retried_once || !failed_twice[step].move_failed ||
            failed_twice.at(step + 1).action == "pair_retry") {
            throw std::logic_error("a second failed attempt must expire the retained plan");
        }
        retried_once = true;
    }
    if (!retried_once) throw std::logic_error("no legal retry after the first failed attempt");
}
#endif

int repetitions(std::string_view text) {
    int count = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), count);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || count < 1) {
        throw std::invalid_argument("repetitions must be a positive integer");
    }
    return count;
}

void runExperiment(int count, dmf::RouteDecisionTrace* trace) {
    std::cout << "repeat,mode,scenario,step,a_x,a_y,b_x,b_y,a_plan_x,a_plan_y,b_plan_x,b_plan_y,"
                 "action,detour_searches,pair_recovery_failures,failed_move,decision_ns,feedback_ns\n";
    for (int repeat = 0; repeat < count; ++repeat) {
        for (std::size_t slot = 0; slot < modes.size() * scenarios.size(); ++slot) {
            const auto group = (slot + static_cast<std::size_t>(repeat)) %
                               (modes.size() * scenarios.size());
            const auto mode = modes[group / scenarios.size()];
            const auto scenario = scenarios[group % scenarios.size()];
            writeRun(repeat, mode, scenario, run(mode, scenario, trace));
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view command = argc > 1 ? argv[1] : "--trace";
#ifndef DMF_PASSING_BAY_ORIGINAL
        if (argc == 2 && command == "--self-check") {
            selfCheck();
            return 0;
        }
#endif
        if (argc <= 2 && command == "--trace") {
            dmf::RouteDecisionTrace trace{2};
            runExperiment(1, &trace);
            return 0;
        }
        if (argc == 3 && command == "--timings") {
            runExperiment(repetitions(argv[2]), nullptr);
            return 0;
        }
        std::cerr << "usage: passing bay experiment [--trace | --timings repetitions]\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 1;
}
