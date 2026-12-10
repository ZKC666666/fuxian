#include "dmf/router.hpp"
#include "router_workload.hpp"

#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using namespace dmf;
using namespace dmf::benchmark;
using Clock = std::chrono::steady_clock;

struct Mode {
    std::string_view name;
#ifndef DMF_PASSING_BAY_ORIGINAL
    PairRecoveryMode recovery;
#endif
};

#ifdef DMF_PASSING_BAY_ORIGINAL
constexpr Mode modes[]{{"baseline"}};
#else
constexpr Mode modes[]{
    {"early", PairRecoveryMode::Early},
    {"early_retry", PairRecoveryMode::EarlyWithRetry},
};
#endif

void auditPositions(const RouteGrid& grid, const DropletPositions& previous,
                    const DropletPositions& before, const DropletPositions& after, int separation) {
    for (auto first = after.begin(); first != after.end(); ++first) {
        const auto [droplet, cell] = *first;
        if (!grid.open(cell) || manhattanDistance(before.at(droplet), cell) > 1) {
            throw std::logic_error("route left the open grid or moved more than one cell");
        }
        for (auto second = after.begin(); second != first; ++second) {
            const auto [other, other_cell] = *second;
            if (!separated(cell, other_cell, separation) ||
                !separated(cell, before.at(other), separation) ||
                !separated(other_cell, before.at(droplet), separation) ||
                !separated(cell, previous.at(other), separation) ||
                !separated(other_cell, previous.at(droplet), separation)) {
                throw std::logic_error("route violated separation");
            }
        }
    }
}

bool faultScenario(std::string_view name) {
    constexpr auto suffix = std::string_view{"_fault"};
    return name.size() >= suffix.size() && name.substr(name.size() - suffix.size()) == suffix;
}

struct Result {
    std::vector<long long> decisions;
    std::vector<int> searches_at_step;
    std::size_t arrived = 0;
    int fault_step = 0;
    int cleared_step = 0;
};

int searches(const Router& router) {
#ifdef DMF_PASSING_BAY_ORIGINAL
    return router.detourSearches();
#else
    return router.pairSearches();
#endif
}

Result run(const RoutingWorkload& workload, Mode mode, std::ostream* trace) {
    RouteGrid grid(workload);
    DropletPositions positions;
    std::vector<RoutingTask> tasks;
    for (const auto& request : workload.requests) {
        positions.emplace(request.droplet, request.source);
        tasks.push_back({request.droplet, request.droplet, request.target, 0});
    }
    auto previous = positions;
    auditPositions(grid, previous, positions, positions, workload.separation);
#ifdef DMF_PASSING_BAY_ORIGINAL
    (void)mode;
    Router router(workload.width, workload.height, positions, workload.separation,
                  CostFieldMode::WaitForLatest);
#else
    Router router(workload.width, workload.height, positions, workload.separation,
                  CostFieldMode::WaitForLatest, 1, mode.recovery);
#endif
    router.setBlockages(grid.blockageCells());
    router.addTasks(tasks);
    Result result;
    result.decisions.reserve(workload.steps);
    result.searches_at_step.reserve(workload.steps);
    std::set<DropletId> arrived;
    const auto source = workload.requests.at(1).source;
    const Point entrance{source.x, source.y - 1};
    const Point deepest{source.x, source.y - 2};
    int previous_searches = 0;
    for (int step = 1; step <= workload.steps && router.hasTasks(); ++step) {
        const auto start = Clock::now();
        const auto commands = router.planStep();
        const auto stop = Clock::now();
        result.decisions.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count());
        const int search_count = searches(router);
        result.searches_at_step.push_back(search_count - previous_searches);
        previous_searches = search_count;

        auto planned = positions;
        auto actual = positions;
        std::set<DropletId> commanded;
        std::vector<MoveFeedback> feedback;
        feedback.reserve(commands.size());
        for (const auto& move : commands) {
            if (!(positions.at(move.droplet) == move.from) || arrived.count(move.droplet) ||
                !commanded.insert(move.droplet).second) {
                throw std::logic_error("unexpected routing command");
            }
            planned.at(move.droplet) = move.to;
            const bool fails = faultScenario(workload.name) && result.fault_step == 0 &&
                               move.droplet == 2 && move.from == entrance && move.to == deepest;
            if (fails) result.fault_step = step;
            actual.at(move.droplet) = fails ? move.from : move.to;
            feedback.push_back({move.droplet, actual.at(move.droplet)});
        }
        if (commanded.size() + arrived.size() != tasks.size()) {
            throw std::logic_error("routing step lost an active task");
        }
        auditPositions(grid, previous, positions, planned, workload.separation);
        auditPositions(grid, previous, positions, actual, workload.separation);
        previous = positions;
        for (const auto& arrival : router.applyFeedback(feedback)) arrived.insert(arrival.droplet);
        if (positions != actual) throw std::logic_error("reported and actual positions differ");
        if (result.cleared_step == 0 && positions.at(2) == deepest) result.cleared_step = step;
        if (trace) {
            for (const auto& [id, point] : positions) {
                *trace << workload.name << ',' << workload.seed << ',' << mode.name << ',' << step
                       << ',' << id << ',' << planned.at(id).x << ',' << planned.at(id).y << ','
                       << point.x << ',' << point.y << ',' << (arrived.count(id) != 0) << '\n';
            }
        }
    }
    result.arrived = arrived.size();
    return result;
}

template <typename Number>
void writeSamples(const std::vector<Number>& values) {
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i != 0) std::cout << ';';
        std::cout << values[i];
    }
}

void runExperiment(const std::vector<RoutingWorkload>& workloads, int repetitions, std::ostream* trace) {
    std::cout << "case,seed,repeat,mode,droplets,steps,arrived,fault_step,cleared_step,"
                 "spacing_violations,decision_ns,searches_at_step\n";
    for (int repeat = 0; repeat < repetitions; ++repeat) {
        for (std::size_t workload_index = 0; workload_index < workloads.size(); ++workload_index) {
            const auto& workload = workloads[(workload_index + static_cast<std::size_t>(repeat)) % workloads.size()];
            for (std::size_t slot = 0; slot < std::size(modes); ++slot) {
                const auto mode = modes[(slot + static_cast<std::size_t>(repeat)) % std::size(modes)];
                const auto result = run(workload, mode, trace);
                std::cout << workload.name << ',' << workload.seed << ',' << repeat << ',' << mode.name
                          << ',' << workload.requests.size() << ',' << result.decisions.size() << ','
                          << result.arrived << ',' << result.fault_step << ',' << result.cleared_step << ",0,";
                writeSamples(result.decisions);
                std::cout << ',';
                writeSamples(result.searches_at_step);
                std::cout << '\n';
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) {
        std::cerr << "usage: multi passing experiment workloads.txt repetitions [trace.csv]\n";
        return 2;
    }
    try {
        int repetitions = 0;
        const std::string_view argument = argv[2];
        const auto parsed = std::from_chars(argument.data(), argument.data() + argument.size(), repetitions);
        if (parsed.ec != std::errc{} || parsed.ptr != argument.data() + argument.size() || repetitions < 1) {
            throw std::invalid_argument("repetitions must be a positive integer");
        }
        std::ifstream input(argv[1]);
        if (!input) throw std::invalid_argument("cannot open workload input");
        const auto workloads = loadRoutingWorkloads(input);
        std::ofstream trace;
        if (argc == 4) {
            trace.open(argv[3]);
            if (!trace) throw std::invalid_argument("cannot open trace output");
            trace << "case,seed,mode,step,droplet,plan_x,plan_y,actual_x,actual_y,arrived\n";
        }
        runExperiment(workloads, repetitions, trace.is_open() ? &trace : nullptr);
        if (!std::cout || (trace.is_open() && !trace)) throw std::runtime_error("cannot write results");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
