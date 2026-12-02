#include "dmf/router.hpp"
#include "router_workload.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <queue>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace dmf;
using namespace dmf::benchmark;
using Clock = std::chrono::steady_clock;

enum class Method { WaitingAStar, CostField, AsyncCostField };

bool clearOfCurrentAndPrevious(Point target, DropletId id,
                               const DropletPositions& positions,
                               const DropletPositions& previous, int separation) {
    for (const auto& [other, current] : positions) {
        if (id == other) continue;
        if (!separated(target, current, separation)) return false;
        const auto old = previous.find(other);
        if (old != previous.end() && !separated(target, old->second, separation)) return false;
    }
    return true;
}

bool clearOfPlanned(Point target, const DropletPositions& planned, int separation) {
    for (const auto& [other, point] : planned) {
        (void)other;
        if (!separated(target, point, separation)) return false;
    }
    return true;
}

// Static geometry only. Other droplets affect step execution, never the A* path.
std::deque<Point> shortestRoute(const RouteGrid& grid, Point source, Point target) {
    using Entry = std::tuple<int, int, int>;  // f, -g, cell index for deterministic ties.
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
    std::vector<int> distance(grid.cellCount(), std::numeric_limits<int>::max());
    std::vector<int> parent(grid.cellCount(), -1);
    const int start = grid.index(source);
    const int goal = grid.index(target);
    distance[start] = 0;
    open.emplace(manhattanDistance(source, target), 0, start);
    while (!open.empty()) {
        const auto [priority, negative_cost, cell] = open.top();
        (void)priority;
        open.pop();
        const int cost = -negative_cost;
        if (distance[cell] != cost) continue;
        if (cell == goal) {
            std::deque<Point> route;
            for (int next = goal; next != start; next = parent[next]) {
                route.push_front(grid.point(next));
            }
            return route;
        }
        for (const auto next : neighbors(grid.point(cell))) {
            if (!grid.open(next) || distance[grid.index(next)] <= cost + 1) continue;
            const int next_index = grid.index(next);
            distance[next_index] = cost + 1;
            parent[next_index] = cell;
            open.emplace(cost + 1 + manhattanDistance(next, target), -cost - 1, next_index);
        }
    }
    return {};
}

class WaitingAStar {
public:
    WaitingAStar(const RouteGrid& grid, int separation) : grid_(grid), separation_(separation) {}

    void addTasks(const std::vector<RoutingTask>& tasks, const DropletPositions& positions) {
        for (const auto& task : tasks) {
            routes_.emplace(task.droplet, shortestRoute(grid_, positions.at(task.droplet), task.target));
        }
    }

    void replan(const DropletPositions& positions, const DropletPositions& targets) {
        for (auto& [id, route] : routes_) route = shortestRoute(grid_, positions.at(id), targets.at(id));
    }

    std::vector<MoveCommand> planStep(const DropletPositions& positions,
                                      const DropletPositions& previous) const {
        DropletPositions planned;
        std::vector<MoveCommand> moves;
        for (const auto& [id, route] : routes_) {
            const auto from = positions.at(id);
            auto to = from;
            if (!route.empty() && clearOfCurrentAndPrevious(route.front(), id, positions, previous, separation_) &&
                clearOfPlanned(route.front(), planned, separation_)) {
                to = route.front();
            }
            planned.emplace(id, to);
            moves.push_back({id, from, to});
        }
        return moves;
    }

    void acceptMoves(const std::vector<MoveCommand>& moves, const std::set<DropletId>& arrivals) {
        for (const auto& move : moves) {
            if (!(move.from == move.to)) routes_.at(move.droplet).pop_front();
        }
        for (const auto id : arrivals) routes_.erase(id);
    }

private:
    const RouteGrid& grid_;
    int separation_;
    std::map<DropletId, std::deque<Point>> routes_;
};

DropletPositions verifiedPositions(const std::vector<MoveCommand>& moves, const RouteGrid& grid,
                                   const DropletPositions& current, const DropletPositions& previous,
                                   int separation) {
    DropletPositions planned;
    for (const auto& move : moves) {
        if (!(current.at(move.droplet) == move.from) || !grid.open(move.to) ||
            manhattanDistance(move.from, move.to) > 1 ||
            !clearOfCurrentAndPrevious(move.to, move.droplet, current, previous, separation) ||
            !clearOfPlanned(move.to, planned, separation) ||
            !planned.emplace(move.droplet, move.to).second) {
            throw std::logic_error("invalid movement for droplet " + std::to_string(move.droplet));
        }
    }
    if (planned.size() != current.size()) throw std::logic_error("movement is missing an active droplet");
    return planned;
}

struct BlockageSample {
    BlockageChange change;
    std::string_view status;
    int count;
    int covered;
    long long update_ns = 0;
    long long setup_ns = 0;
    long long decision_ns = 0;

    long long totalNs() const { return update_ns + setup_ns + decision_ns; }
};

struct Result {
    int admitted = 0;
    int completed = 0;
    int queued = 0;
    int in_flight = 0;
    int last_arrival_step = 0;
    int last_completion_gap = 0;
    int motionless_busy_steps = 0;
    long long moved_droplet_steps = 0;
    long long waiting_droplet_steps = 0;
    long long setup_ns = 0;
    long long decision_ns = 0;
    int peak_active_droplets = 0;
    int steps_at_capacity = 0;
    long long active_droplet_steps = 0;
    long long p95_total_decision_ns = 0;
    std::vector<BlockageSample> blockage_samples;
    int stale_field_decisions = 0;
    int field_swaps = 0;
    int synchronous_field_refreshes = 0;
};

long long elapsedNs(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

long long p95Ns(std::vector<long long>& samples) {
    if (samples.empty()) return 0;
    // Nearest rank rounds 95% of the sample count up to the next integer.
    const auto selected = samples.end() - samples.size() / 20 - 1;
    std::nth_element(samples.begin(), selected, samples.end());
    return *selected;
}

struct TraceOutput {
    std::ostream& stream;
    RouteDecisionTrace decision;

    void writeStep(int step, const std::vector<MoveCommand>& moves, const DropletPositions& previous,
                   const DropletPositions& targets, const std::vector<RoutingTask>& added,
                   const std::set<DropletId>& arrivals, int completed, std::size_t queued) {
        for (const auto& move : moves) {
            const bool admitted = std::any_of(added.begin(), added.end(),
                [&](const RoutingTask& task) { return task.droplet == move.droplet; });
            const auto old = previous.find(move.droplet);
            const auto before = old == previous.end() ? move.from : old->second;
            const auto target = targets.at(move.droplet);
            stream << step << ',' << move.droplet << ',' << before.x << ',' << before.y
                   << ',' << move.from.x << ',' << move.from.y << ',' << move.to.x << ',' << move.to.y
                   << ',' << target.x << ',' << target.y << ',' << admitted
                   << ',' << arrivals.count(move.droplet) << ',' << completed << ',' << queued << ',';
            if (move.droplet == decision.droplet) stream << decision.action;
            stream << ',';
            if (move.droplet == decision.droplet) {
                const char* separator = "";
                for (const auto& candidate : decision.candidates) {
                    stream << separator << candidate.point.x << ':' << candidate.point.y << '=';
                    if (candidate.rejection.empty()) {
                        stream << candidate.cost << '/' << candidate.future_cost << '/' << candidate.backtracks;
                    } else {
                        stream << candidate.rejection;
                    }
                    separator = ";";
                }
            }
            stream << '\n';
        }
    }
};

Result run(const RoutingWorkload& workload, Method method, TraceOutput* trace = nullptr) {
    RouteGrid grid(workload);
    const int separation = workload.separation;
    DropletPositions positions;
    DropletPositions previous;
    DropletPositions targets;
    std::optional<Router> router;
    WaitingAStar astar(grid, separation);
    if (method != Method::WaitingAStar) {
        const auto mode = method == Method::AsyncCostField ? CostFieldMode::Asynchronous : CostFieldMode::WaitForLatest;
        router.emplace(workload.width, workload.height, positions, separation, mode);
        router->setBlockages(grid.blockageCells());
    }
    std::optional<DynamicBlockages> obstacles;
    if (workload.blockage_limits) obstacles.emplace(workload);
    Result result;
    std::vector<long long> step_decision_ns(workload.steps, 0);
    std::deque<std::size_t> queue;
    std::size_t next_request = 0;
    for (int step = 1; step <= workload.steps; ++step) {
        BlockageSample* applied_change = nullptr;
        if (obstacles) {
            if (const auto* change = obstacles->changeAt(step)) {
                const auto status = obstacles->apply(*change, grid, positions, targets);
                auto& sample = result.blockage_samples.emplace_back(
                    BlockageSample{*change, status, obstacles->count(), obstacles->covered()});
                if (sample.status == "applied") {
                    const auto start = Clock::now();
                    if (router) router->setBlockages(grid.blockageCells());
                    else astar.replan(positions, targets);
                    sample.update_ns = elapsedNs(start);
                    applied_change = &sample;
                }
            }
        }
        while (next_request < workload.requests.size() &&
               workload.requests[next_request].release_step == step) {
            queue.push_back(next_request++);
        }

        std::vector<RoutingTask> added;
        for (auto request = queue.begin(); request != queue.end() &&
             positions.size() < static_cast<std::size_t>(workload.capacity);) {
            const auto& task = workload.requests[*request];
            const auto id = task.droplet == 0 ? static_cast<DropletId>(*request + 1) : task.droplet;
            if ((obstacles && (!grid.open(task.source) || !grid.open(task.target))) ||
                !clearOfCurrentAndPrevious(task.source, id, positions, previous, separation)) {
                ++request;
                continue;
            }
            positions.emplace(id, task.source);
            targets.emplace(id, task.target);
            added.push_back({id, id, task.target, 0});
            request = queue.erase(request);
        }
        result.admitted += static_cast<int>(added.size());
        const int active = static_cast<int>(positions.size());
        result.peak_active_droplets = std::max(result.peak_active_droplets, active);
        result.active_droplet_steps += active;
        if (active == workload.capacity) ++result.steps_at_capacity;
        if (positions.empty()) {
            previous.clear();
            if (router) router->recordIdleStep();
            continue;
        }

        long long setup_ns = 0;
        if (!added.empty()) {
            const auto start = Clock::now();
            if (router) {
                if (!router->addTasks(added).empty()) throw std::logic_error("unexpected immediate arrival");
            } else {
                astar.addTasks(added, positions);
            }
            setup_ns = elapsedNs(start);
        }
        const auto start = Clock::now();
        const auto moves = router
            ? router->planStep(trace && trace->decision.droplet != 0 ? &trace->decision : nullptr)
            : astar.planStep(positions, previous);
        const auto decision_ns = elapsedNs(start);
        result.setup_ns += setup_ns;
        result.decision_ns += decision_ns;
        step_decision_ns[step - 1] = setup_ns + decision_ns;
        if (applied_change) {
            applied_change->setup_ns = setup_ns;
            applied_change->decision_ns = decision_ns;
        }
        auto proposed = verifiedPositions(moves, grid, positions, previous, separation);

        bool any_moved = false;
        std::set<DropletId> arrivals;
        for (const auto& move : moves) {
            if (move.from == move.to) ++result.waiting_droplet_steps;
            else {
                ++result.moved_droplet_steps;
                any_moved = true;
            }
            if (move.to == targets.at(move.droplet)) arrivals.insert(move.droplet);
        }
        if (!any_moved) ++result.motionless_busy_steps;
        if (trace) {
            trace->writeStep(step, moves, previous, targets, added, arrivals,
                             result.completed + static_cast<int>(arrivals.size()), queue.size());
        }
        previous = positions;
        if (router) {
            std::vector<MoveFeedback> feedback;
            for (const auto& move : moves) feedback.push_back({move.droplet, move.to});
            std::set<DropletId> confirmed;
            for (const auto& arrival : router->applyFeedback(feedback)) {
                if (arrival.operation != arrival.droplet || !confirmed.insert(arrival.droplet).second) {
                    throw std::logic_error("wrong arrival identity");
                }
            }
            if (confirmed != arrivals || proposed != positions) {
                throw std::logic_error("Router feedback did not match verified positions and arrivals");
            }
        } else {
            astar.acceptMoves(moves, arrivals);
            positions = std::move(proposed);
        }

        if (!arrivals.empty()) result.last_arrival_step = step;
        result.completed += static_cast<int>(arrivals.size());
        for (const auto id : arrivals) {
            positions.erase(id);
            targets.erase(id);
        }
    }
    result.queued = static_cast<int>(queue.size());
    result.in_flight = static_cast<int>(positions.size());
    result.last_completion_gap = workload.steps - result.last_arrival_step;
    result.p95_total_decision_ns = p95Ns(step_decision_ns);
    if (router && obstacles) {
        result.stale_field_decisions = router->staleFieldDecisions();
        result.field_swaps = router->asyncFieldSwaps();
        result.synchronous_field_refreshes = router->synchronousFieldRefreshes();
    }
    if (next_request != workload.requests.size() ||
        result.queued + result.admitted != static_cast<int>(next_request) ||
        result.in_flight + result.completed != result.admitted) {
        throw std::logic_error("request accounting did not balance");
    }
    return result;
}

void require(bool condition, const char* failure) {
    if (!condition) throw std::logic_error(failure);
}

void selfCheck() {
    const RoutingWorkload detour{"detour", 0, 7, 5, 10, 1, 2,
                                 {{{2, 1}, 2, 2}}, {{1, {0, 1}, {6, 1}}}};
    const RoutingWorkload queued{"queue", 0, 7, 7, 2, 1, 2,
                                 {}, {{1, {0, 0}, {2, 0}}, {1, {0, 4}, {4, 4}}}};
    for (const auto method : {Method::WaitingAStar, Method::CostField}) {
        const auto routed = run(detour, method);
        require(routed.completed == 1 && routed.last_arrival_step == 8 &&
                    routed.moved_droplet_steps == 8 && routed.waiting_droplet_steps == 0,
                "single droplet should make the 8-step detour around the rectangle");
        require(routed.peak_active_droplets == 1 && routed.active_droplet_steps == 8 &&
                    routed.steps_at_capacity == 8,
                "occupancy should count the arrival step and exclude the two idle steps");
        const auto capacity = run(queued, method);
        require(capacity.admitted == 1 && capacity.completed == 1 && capacity.queued == 1,
                "capacity-limited simulation lost a queued request");
    }
    const RoutingWorkload opposing{"opposing", 0, 9, 9, 80, 2, 2, {},
                                   {{1, {1, 4}, {7, 4}}, {1, {7, 4}, {1, 4}}}};
    const auto baseline = run(opposing, Method::WaitingAStar);
    require(baseline.completed == 0 && baseline.in_flight == 2 && baseline.motionless_busy_steps > 0,
            "waiting A* should correctly report the opposing tasks left unfinished");
    const auto router = run(opposing, Method::CostField);
    require(router.completed == 2 && router.in_flight == 0, "cost-field Router did not pass the opposing tasks");

    std::ifstream corridor_input(DMF_ROUTER_DYNAMIC_CHECK_PATH);
    require(static_cast<bool>(corridor_input), "cannot read the dynamic corridor fixture");
    const auto corridor = loadRoutingWorkloads(corridor_input).front();
    for (const auto method : {Method::WaitingAStar, Method::AsyncCostField}) {
        const auto routed = run(corridor, method);
        require(routed.blockage_samples.size() == 4 &&
                    routed.blockage_samples[0].status == "active_target" &&
                    routed.blockage_samples[1].status == "occupied" &&
                    routed.blockage_samples[2].status == "applied" &&
                    routed.blockage_samples[3].status == "applied",
                "only the two safe corridor changes should apply");
        require(routed.completed == 1 && routed.last_arrival_step >= 12,
                "corridor task should resume after the gate reopens at step 8");
        if (method == Method::WaitingAStar) {
            require(routed.waiting_droplet_steps == 4 && routed.last_arrival_step == 12,
                    "A* should wait for four closed steps and replan after reopening");
        }
    }
}

void writeBlockageResults(std::ostream& out, std::ostream& events, const RoutingWorkload& workload,
                          std::string_view method, const Result& result) {
    std::vector<long long> applied_times;
    long long update_ns = 0;
    long long decision_ns = 0;
    long long total_ns = 0;
    for (const auto& sample : result.blockage_samples) {
        const auto& change = sample.change;
        const auto& rectangle = change.rectangle;
        events << workload.name << ',' << workload.seed << ',' << method << ',' << change.step
               << ',' << (change.add ? "add" : "remove") << ',' << rectangle.top_left.x
               << ',' << rectangle.top_left.y << ',' << rectangle.width << ',' << rectangle.height
               << ',' << sample.status << ',' << sample.count << ',' << sample.covered
               << ',' << sample.update_ns / 1000.0 << ',' << sample.setup_ns / 1000.0
               << ',' << sample.decision_ns / 1000.0 << ',' << sample.totalNs() / 1000.0 << '\n';
        if (sample.status != "applied") continue;
        applied_times.push_back(sample.totalNs());
        update_ns += sample.update_ns;
        decision_ns += sample.decision_ns;
        total_ns += sample.totalNs();
    }
    const auto applied = applied_times.size();
    const double divisor = 1000.0 * std::max(applied, std::size_t{1});
    out << ',' << result.blockage_samples.size() << ',' << applied
        << ',' << result.blockage_samples.size() - applied << ',' << update_ns / divisor
        << ',' << decision_ns / divisor << ',' << total_ns / divisor << ',' << p95Ns(applied_times) / 1000.0
        << ',' << result.stale_field_decisions << ',' << result.field_swaps << ',' << result.synchronous_field_refreshes;
}

void writeResults(std::ostream& out, const std::vector<RoutingWorkload>& workloads, std::ostream* events) {
    out << "case,seed,width,height,steps,capacity,separation,rectangles,offered,method,"
           "admitted,completed,queued,in_flight,last_arrival_step,steps_since_last_arrival,"
           "motionless_busy_steps,moved_droplet_steps,waiting_droplet_steps,"
           "throughput_per_100_steps,mean_new_task_us,mean_move_decision_us,mean_total_decision_us,"
           "peak_active_droplets,mean_active_droplets,steps_at_capacity,p95_total_decision_us";
    if (events) {
        out << ",change_requests,changes_applied,changes_skipped,mean_change_update_us,mean_change_move_us,"
               "mean_change_total_us,p95_change_total_us,stale_field_decisions,field_swaps,synchronous_field_refreshes";
        *events << "case,seed,method,step,operation,x,y,width,height,status,rectangles,covered_cells,"
                   "update_us,new_task_us,move_us,total_us\n" << std::fixed << std::setprecision(4);
    }
    out << '\n';
    out << std::fixed << std::setprecision(4);
    for (const auto& workload : workloads) {
        const auto cost_method = events ? Method::AsyncCostField : Method::CostField;
        for (const auto method : {Method::WaitingAStar, cost_method}) {
            const auto name = method == Method::WaitingAStar ? (events ? "sync_astar" : "waiting_astar")
                                                           : (events ? "async_cost_field" : "cost_field");
            const auto r = run(workload, method);
            const double nanoseconds_per_average_us = 1000.0 * workload.steps;
            out << workload.name << ',' << workload.seed << ',' << workload.width << ',' << workload.height
                << ',' << workload.steps << ',' << workload.capacity << ',' << workload.separation
                << ',' << workload.obstacles.size() << ',' << workload.requests.size() << ','
                << name
                << ',' << r.admitted << ',' << r.completed << ',' << r.queued << ',' << r.in_flight
                << ',' << r.last_arrival_step << ',' << r.last_completion_gap << ',' << r.motionless_busy_steps
                << ',' << r.moved_droplet_steps << ',' << r.waiting_droplet_steps
                << ',' << 100.0 * r.completed / workload.steps
                << ',' << r.setup_ns / nanoseconds_per_average_us
                << ',' << r.decision_ns / nanoseconds_per_average_us
                << ',' << (r.setup_ns + r.decision_ns) / nanoseconds_per_average_us
                << ',' << r.peak_active_droplets
                << ',' << static_cast<double>(r.active_droplet_steps) / workload.steps
                << ',' << r.steps_at_capacity << ',' << r.p95_total_decision_ns / 1000.0;
            if (events) writeBlockageResults(out, *events, workload, name, r);
            out << '\n';
        }
    }
}

void requireDistinctFiles(const char* input_path, const char* output_path) {
    std::error_code path_error;
    if (std::filesystem::equivalent(input_path, output_path, path_error)) {
        throw std::invalid_argument("inputs and results must be different files");
    }
}

int integerArg(std::string_view argument) {
    int value = 0;
    const auto result = std::from_chars(argument.data(), argument.data() + argument.size(), value);
    if (result.ec != std::errc{} || result.ptr != argument.data() + argument.size()) {
        throw std::invalid_argument("trace seed and watched droplet must be integers");
    }
    return value;
}

int runTrace(int argc, char** argv) {
    if (argc < 6 || argc > 7) {
        std::cerr << "usage: dmf_router_benchmark --trace workloads.txt CASE SEED trace.csv [DROPLET]\n";
        return 2;
    }
    const auto seed = integerArg(argv[4]);
    const auto watched = argc == 7 ? integerArg(argv[6]) : 0;
    if (argc == 7 && watched <= 0) throw std::invalid_argument("watched droplet must be positive");
    std::ifstream input(argv[2]);
    if (!input) throw std::runtime_error("cannot read trace inputs");
    const auto workloads = loadRoutingWorkloads(input);
    const auto workload = std::find_if(workloads.begin(), workloads.end(), [&](const auto& candidate) {
        return candidate.name == argv[3] && candidate.seed == seed;
    });
    if (workload == workloads.end()) throw std::invalid_argument("trace case and seed not found");
    requireDistinctFiles(argv[2], argv[5]);
    std::ofstream output(argv[5]);
    if (!output) throw std::runtime_error("cannot open trace output");
    output << "step,droplet,previous_x,previous_y,from_x,from_y,to_x,to_y,target_x,target_y,"
              "admitted,arrived,completed_total,queued,action,candidates\n";
    TraceOutput trace{output, RouteDecisionTrace{watched}};
    const auto method = workload->blockage_limits ? Method::AsyncCostField : Method::CostField;
    const auto result = run(*workload, method, &trace);
    output.close();
    if (!output) throw std::runtime_error("cannot write trace output");
    std::cout << "trace " << workload->name << ' ' << workload->seed << " completed=" << result.completed
              << " last_arrival=" << result.last_arrival_step << " queued=" << result.queued
              << " in_flight=" << result.in_flight << " moved_steps=" << result.moved_droplet_steps
              << " waiting_steps=" << result.waiting_droplet_steps
              << " motionless_busy_steps=" << result.motionless_busy_steps << '\n';
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc >= 2 && std::string_view(argv[1]) == "--trace") return runTrace(argc, argv);
        if (argc == 2 && std::string_view(argv[1]) == "--self-check") {
            selfCheck();
            std::cout << "router benchmark self-check: passed (detour, opposing routes, queued request, dynamic corridor)\n";
            return 0;
        }
        if (argc > 3) {
            std::cerr << "usage: dmf_router_benchmark [workloads.txt] [results.csv], or --self-check\n";
            return 2;
        }
        const char* input_path = argc > 1 ? argv[1] : DMF_ROUTER_WORKLOAD_PATH;
        const char* output_path = argc > 2 ? argv[2] : "router_benchmark.csv";
        std::ifstream input(input_path);
        if (!input) throw std::runtime_error("cannot read benchmark inputs");
        const auto workloads = loadRoutingWorkloads(input);
        const bool dynamic = workloads.front().blockage_limits.has_value();
        if (std::any_of(workloads.begin(), workloads.end(), [&](const auto& workload) {
                return workload.blockage_limits.has_value() != dynamic;
            })) {
            throw std::invalid_argument("use separate input files for static and dynamic workloads");
        }
        requireDistinctFiles(input_path, output_path);
        const std::string events_path = std::string(output_path) + ".events.csv";
        std::ofstream events;
        if (dynamic) {
            requireDistinctFiles(input_path, events_path.c_str());
            requireDistinctFiles(output_path, events_path.c_str());
            events.open(events_path);
            if (!events) throw std::runtime_error("cannot open blockage event output");
        }
        std::ofstream output(output_path);
        if (!output) throw std::runtime_error("cannot open benchmark output");
        writeResults(output, workloads, dynamic ? &events : nullptr);
        output.close();
        if (!output) throw std::runtime_error("cannot write benchmark output");
        if (dynamic) {
            events.close();
            if (!events) throw std::runtime_error("cannot write blockage event output");
            std::cout << "wrote blockage events to " << events_path << '\n';
        }
        std::cout << "wrote " << output_path << " with " << workloads.size() * 2 << " trials\n";
    } catch (const std::exception& error) {
        std::cerr << "router benchmark: " << error.what() << '\n';
        return 1;
    }
}
