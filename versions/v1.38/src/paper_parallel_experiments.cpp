#include "dmf/batch_plan.hpp"
#include "dmf/experiment_metrics.hpp"
#include "paper_group_timeline.hpp"
#include "paper_parallel_case.hpp"
#include "paper_trial_config.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using dmf::paper::group_count;
using dmf::paper::sourceName;
using dmf::paper::mixName;
using dmf::paper::detectName;
using dmf::paper::sourcePorts;
using dmf::paper::outcomesFor;
using dmf::paper::feedbackFor;
using dmf::paper::ParallelCase;
using dmf::paper::TrialSettings;
using dmf::paper::CalibrationCase;
constexpr int max_steps = 1000;
constexpr dmf::DropletId watched_droplet = 1;
constexpr char regression_pattern[] = "WOOOOOWWW";
constexpr std::array<int, 4> output_probabilities{100, 90, 70, 50};
ParallelCase tableIvCase(int droplet_side, int groups = group_count) {
    auto config = dmf::paper::caseForGroups(groups);
    if (!config || (droplet_side == 3 && groups != group_count)) {
        throw std::invalid_argument("unsupported Table IV droplet size and group count");
    }
    config->chip_side *= droplet_side;
    config->droplet_side = droplet_side;
    return *config;
}

struct TableIiiPilot {
    ParallelCase chip{16, 2, 2};
    TrialSettings settings{};
    std::string pattern;
};

TableIiiPilot readTableIiiPilot(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read Table III pilot input");
    TableIiiPilot pilot;
    auto& settings = pilot.settings;
    settings.inlets.emplace();
    std::string field;
    int side = 0;
    if (!(input >> field >> side) || field != "board" || side != pilot.chip.chip_side) {
        throw std::invalid_argument("expected board 16");
    }
    input >> field;
    if (field == "groups") {
        if (!(input >> pilot.chip.groups >> field) || pilot.chip.groups < 2 || pilot.chip.groups > 4) {
            throw std::invalid_argument("expected 2 to 4 Table III groups");
        }
    }
    if (field != "mix_cycles" || !(input >> settings.mix_cycles >> field >> settings.detect_cycles) ||
        settings.mix_cycles != 5 || field != "detect_cycles" ||
        settings.detect_cycles < 1 || settings.detect_cycles > 200) {
        throw std::invalid_argument("expected mix_cycles 5 and detect_cycles between 1 and 200");
    }
    std::set<std::pair<int, int>> coordinates;
    const auto readPort = [&](const std::string& label) {
        dmf::Point point{};
        const int edge = side - 1;
        if (!(input >> field >> point.x >> point.y) || field != label ||
            point.x < 0 || point.x > edge || point.y < 0 || point.y > edge ||
            (point.x != 0 && point.x != edge && point.y != 0 && point.y != edge)) {
            throw std::invalid_argument("invalid board port " + label);
        }
        for (const auto& [x, y] : coordinates) {
            if (std::max(std::abs(x - point.x), std::abs(y - point.y)) < 2) {
                throw std::invalid_argument("ports violate minimum separation");
            }
        }
        coordinates.emplace(point.x, point.y);
        return point;
    };
    settings.output_port = readPort("output");
    settings.waste_port = readPort("waste");
    for (int group = 0; group < pilot.chip.groups; ++group) {
        for (const char side_name : {'a', 'b'}) {
            const auto label = sourceName(group, side_name);
            settings.inlets->emplace(label, readPort(label));
        }
    }
    if (!(input >> pilot.pattern) || pilot.pattern.size() != static_cast<std::size_t>(pilot.chip.groups) ||
        pilot.pattern.find_first_not_of("OW") != std::string::npos || input >> field) {
        throw std::invalid_argument("expected one O/W branch per group and no trailing fields");
    }
    return pilot;
}

enum class TrialMode { Immediate, AfterBatch, StaticBatch, BatchPlan };
enum class TrialSuite { ScenarioOne, AllScenarios, CompareTerminal, CompareBatch };

const char* modeName(TrialMode mode) {
    switch (mode) {
        case TrialMode::Immediate: return "immediate";
        case TrialMode::AfterBatch: return "after_batch";
        case TrialMode::StaticBatch: return "static_batch";
        case TrialMode::BatchPlan: return "batch_plan";
    }
    throw std::logic_error("unknown branch mode");
}

std::string csvText(const std::string& value) {
    std::string quoted = "\"";
    for (const char c : value) {
        if (c == '"') quoted += '"';
        quoted += c;
    }
    return quoted + '"';
}

const char* stateName(dmf::OperationState state) {
    switch (state) {
        case dmf::OperationState::Waiting: return "waiting";
        case dmf::OperationState::Placed: return "placed";
        case dmf::OperationState::Running: return "running";
        case dmf::OperationState::Completed: return "completed";
    }
    throw std::logic_error("unknown operation state");
}

void writeTraceStep(std::ostream& out, const dmf::StepReport& report,
                    const dmf::RouteDecisionTrace& decision,
                    const dmf::DropletPositions& positions,
                    const dmf::UpperLayer& upper, dmf::OperationState mix,
                    dmf::OperationState detect) {
    const auto point = [&out](dmf::Point p) { out << '(' << p.x << ',' << p.y << ')'; };
    const auto module = [&](const dmf::VirtualModule& m) {
        out << ' ' << m.id << '@';
        point(m.top_left);
        out << ':' << m.side;
    };
    out << "step=" << report.step << " mix_0=" << stateName(mix)
        << " detect_0=" << stateName(detect)
        << " stale_uses=" << report.stale_field_decisions;
    if (report.batch_plans != 0) out << " planned_route_steps=" << report.planned_route_steps;
    if (report.replayed_route_steps != 0) out << " replayed_terminal_moves";
    out << " positions_end:";
    for (const auto& [droplet, position] : positions) {
        out << " d" << droplet << '@';
        point(position);
    }
    out << " | active_end:";
    for (const auto& m : upper.activeBlockages()) module(m);
    out << " | reserved_end:";
    for (const auto& m : upper.upcomingBlockages()) module(m.module);
    out << '\n';
    if (decision.action.empty()) return;

    out << "  d" << decision.droplet << ' ' << decision.action << " from=";
    point(decision.from);
    out << " target=";
    point(decision.target);
    out << " chosen=";
    point(decision.chosen);
    out << " layout=" << decision.layout_version;
    if (decision.field_version) out << " field=" << *decision.field_version;
    for (const auto& candidate : decision.candidates) {
        out << " | ";
        point(candidate.point);
        if (!candidate.rejection.empty()) {
            out << '=' << candidate.rejection;
        } else {
            out << "=score:" << candidate.cost << "/next:" << candidate.future_cost;
            if (candidate.backtracks) out << "/backtrack";
        }
    }
    out << '\n';
}

struct TrialMilestones {
    int first_detect = 0;
    int last_detect = 0;
    int first_terminal_dispatch = 0;
    int first_terminal_move = 0;
    int first_output_move = 0;
    int last_output_arrival = 0;
    int completed_detections = 0;
    int output_arrivals = 0;
    std::map<dmf::DropletId, dmf::OperationType> terminal_droplets;

    void observe(const dmf::StepReport& report, const dmf::DynamicDag& dag) {
        for (const auto op : report.completed) {
            if (dag.operationType(op) != dmf::OperationType::Detect) continue;
            if (first_detect == 0) first_detect = report.step;
            last_detect = report.step;
            ++completed_detections;
        }
        for (const auto& task : report.routing_tasks) {
            const auto type = dag.operationType(task.operation);
            if (type == dmf::OperationType::Output || type == dmf::OperationType::Waste) {
                if (first_terminal_dispatch == 0) first_terminal_dispatch = report.step;
                terminal_droplets.emplace(task.droplet, type);
            }
        }
        if (first_terminal_move == 0 || first_output_move == 0) {
            for (std::size_t i = 0; i < report.moves.size(); ++i) {
                const auto& move = report.moves[i];
                const auto terminal = terminal_droplets.find(move.droplet);
                if (terminal == terminal_droplets.end() ||
                    report.observed.at(i).observed == move.from) continue;
                if (first_terminal_move == 0) first_terminal_move = report.step;
                if (first_output_move == 0 && terminal->second == dmf::OperationType::Output) {
                    first_output_move = report.step;
                }
                if (first_terminal_move != 0 && first_output_move != 0) break;
            }
        }
        for (const auto& arrival : report.route_arrivals) {
            const auto terminal = terminal_droplets.find(arrival.droplet);
            if (terminal == terminal_droplets.end()) continue;
            if (terminal->second == dmf::OperationType::Output) {
                last_output_arrival = report.step;
                ++output_arrivals;
            }
            terminal_droplets.erase(terminal);
        }
    }
};

struct TrialResult {
    dmf::ExperimentSummary metrics;
    int detour_searches;
    int synchronous_field_refreshes;
    std::string timeout;
    std::string failure;
    TrialMilestones milestones;
    int replayed_batch_cycles = 0;
    std::vector<dmf::paper::GroupTiming> groups;
};

TrialResult runTrial(const ParallelCase& config, const std::vector<std::string>& outcomes,
                     TrialMode mode,
                     dmf::CostFieldMode field_mode = dmf::CostFieldMode::Asynchronous,
                     std::ostream* trace = nullptr,
                     const TrialSettings* override_settings = nullptr,
                     bool capture_groups = false) {
    if (outcomes.size() != static_cast<std::size_t>(config.groups)) {
        throw std::invalid_argument("branch pattern does not match group count");
    }
    const bool whole_batch = mode == TrialMode::BatchPlan;
    const auto protocol = dmf::paper::makeProtocol(config);
    dmf::DynamicDag dag(whole_batch ? dmf::batchPlanningProtocol(protocol) : protocol);
    const auto start_block = dag.activateStart({});
    std::optional<dmf::paper::GroupTimeline> group_timeline;
    std::vector<dmf::paper::GroupTiming> executed_groups;
    if (capture_groups) {
        group_timeline.emplace(config.groups, dag, start_block);
        if (whole_batch) executed_groups = group_timeline->groups();
    }
    if (dag.operationCount() != 4 * config.groups) {
        throw std::logic_error("wrong number of generated operations");
    }
    dmf::DropletPositions positions;
    const int module_side = 3 * config.droplet_side;
    dmf::VirtualChip chip(config.modules_per_side, config.modules_per_side, module_side,
                         config.chip_side, config.chip_side);
    const TrialSettings defaults{config.outputPort()};
    const auto& settings = override_settings ? *override_settings : defaults;
    dmf::UpperLayer upper(
        dag, chip,
        {{dmf::OperationType::Dispense, {config.droplet_side, config.droplet_side, 1}},
         {dmf::OperationType::Mix, {module_side, module_side, settings.mix_cycles}},
         {dmf::OperationType::Detect, {module_side, module_side, settings.detect_cycles}}},
        positions,
        {{dmf::OperationType::Output, settings.output_port},
         {dmf::OperationType::Waste, settings.waste_port.value_or(config.wastePort())}},
        settings.inlets ? *settings.inlets : sourcePorts(config), 2, config.droplet_side);
    dmf::Router router(chip.width(), chip.height(), positions, upper.minimumSeparation(),
                       field_mode, upper.dropletSide());
    const auto feedback = whole_batch ? dmf::paper::planningFeedbackFor(config.groups)
                                      : feedbackFor(outcomes);
    auto branch_mode = dmf::BranchActivationMode::Immediate;
    if (mode == TrialMode::AfterBatch) branch_mode = dmf::BranchActivationMode::AfterBatch;
    if (mode == TrialMode::StaticBatch) branch_mode = dmf::BranchActivationMode::StaticBatch;
    dmf::ExecutionLoop loop(
        dag, upper, router,
        [&](int operation) {
            const auto& name = dag.operation(operation).spec_id;
            const auto found = feedback.find(name);
            return found == feedback.end() ? dmf::CompletionFeedback{{}, std::nullopt}
                                           : found->second;
        }, {}, {}, branch_mode);
    dmf::ExperimentMetrics metrics(chip.width(), chip.height(),
                                   router.minimumSeparation(), router.dropletSide());
    std::map<dmf::DropletId, dmf::Point> active_targets;
    int activated_outputs = 0;
    int activated_waste = 0;
    const auto mix = dag.operationFor(start_block, mixName(0));
    const auto detect = dag.operationFor(start_block, detectName(0));
    dmf::RouteDecisionTrace decision{watched_droplet};
    TrialMilestones milestones;
    std::string failure;
    dmf::BatchPlan plan;
    dmf::DropletPositions executed_positions;
    int replayed_batch_cycles = 0;
    std::map<dmf::OperationInstanceId, int> detect_groups;
    if (whole_batch) {
        for (int group = 0; group < config.groups; ++group) {
            detect_groups.emplace(dag.operationFor(start_block, detectName(group)), group);
        }
    }

    using Clock = std::chrono::steady_clock;
    for (int step = 0; step < max_steps && !loop.allDone(); ++step) {
        const auto start = Clock::now();
        dmf::StepReport report;
        try {
            report = loop.step(trace ? &decision : nullptr);
            if (whole_batch) {
                plan.push_back(dmf::captureBatchStep(report, dag, positions));
                report.batch_planning_microseconds =
                    std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
                report.routing_microseconds = 0;  // This Router call was part of advance planning.
                if (loop.allDone()) {
                    const auto replay_start = Clock::now();
                    std::map<dmf::OperationInstanceId, std::string> observed_outcomes;
                    dmf::replayBatch(plan, executed_positions, [&](dmf::OperationInstanceId op) {
                        const auto group = detect_groups.find(op);
                        if (group != detect_groups.end()) {
                            observed_outcomes.emplace(op, outcomes.at(group->second));
                        }
                    });
                    if (executed_positions != positions) {
                        throw std::logic_error("batch replay and planned end state differ");
                    }
                    report.replay_microseconds = std::chrono::duration_cast<std::chrono::microseconds>(
                        Clock::now() - replay_start).count();
                    replayed_batch_cycles += static_cast<int>(plan.size());
                    report.batch_plans = 1;
                    report.activated_blocks = dmf::releaseBatchBranches(
                        plan, protocol, dag, observed_outcomes);
                    plan.clear();
                }
            }
        } catch (const std::exception& error) {
            if (!override_settings) throw;
            failure = error.what();
            break;
        }
        const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(
            Clock::now() - start).count();
        metrics.observe(report, positions, micros);
        if (override_settings || whole_batch) milestones.observe(report, dag);
        if (group_timeline) {
            group_timeline->observe(report, dag);
            // A partial forecast is not an executed batch.
            if (whole_batch && report.batch_plans != 0) executed_groups = group_timeline->groups();
        }
        for (const auto block : report.activated_blocks) {
            if (dag.blockName(block) == "output") ++activated_outputs;
            else if (dag.blockName(block) == "waste") ++activated_waste;
        }
        for (const auto& task : report.routing_tasks) {
            active_targets[task.droplet] = task.target;
        }
        for (const auto& arrival : report.route_arrivals) {
            active_targets.erase(arrival.droplet);
        }
        if (trace) {
            writeTraceStep(*trace, report, decision, positions, upper,
                           dag.operation(mix).state, dag.operation(detect).state);
        }
    }
    if (group_timeline && !whole_batch) executed_groups = group_timeline->groups();
    TrialResult result{metrics.summary(), router.detourSearches(),
                       router.synchronousFieldRefreshes(), {}, std::move(failure),
                       std::move(milestones), replayed_batch_cycles, std::move(executed_groups)};
    if (!result.failure.empty()) return result;
    if (!loop.allDone()) {
        int waiting = 0;
        int placed = 0;
        int running = 0;
        int completed = 0;
        for (int group = 0; group < config.groups; ++group) {
            for (const auto& name : {sourceName(group, 'a'), sourceName(group, 'b'),
                                     mixName(group), detectName(group)}) {
                switch (dag.operation(dag.operationFor(start_block, name)).state) {
                    case dmf::OperationState::Waiting: ++waiting; break;
                    case dmf::OperationState::Placed: ++placed; break;
                    case dmf::OperationState::Running: ++running; break;
                    case dmf::OperationState::Completed: ++completed; break;
                }
            }
        }
        std::ostringstream message;
        message << config.groups << "-mix trial timed out: waiting=" << waiting
                << " placed=" << placed << " running=" << running
                << " completed=" << completed << " droplets=" << positions.size()
                << " routes_active=" << router.hasTasks()
                << " blocks=" << dag.blockCount();
        for (const auto& [droplet, position] : positions) {
            message << " d" << droplet << "@" << position.x << ':' << position.y;
            const auto target = active_targets.find(droplet);
            if (target != active_targets.end()) {
                message << "->" << target->second.x << ':' << target->second.y;
            }
        }
        for (int group = 0; group < config.groups; ++group) {
            for (const auto& name : {mixName(group), detectName(group)}) {
                const auto state = dag.operation(dag.operationFor(start_block, name)).state;
                if (state != dmf::OperationState::Completed) {
                    message << ' ' << name << '=' << static_cast<int>(state);
                }
            }
        }
        result.timeout = message.str();
        return result;
    }
    if (!positions.empty() || dag.blockCount() != config.groups + 1 ||
        dag.operationCount() != 5 * config.groups) {
        throw std::logic_error("parallel trial did not finish cleanly");
    }
    const int expected_outputs = static_cast<int>(std::count(
        outcomes.begin(), outcomes.end(), "output"));
    if (activated_outputs != expected_outputs ||
        activated_waste != config.groups - expected_outputs) {
        throw std::logic_error("parallel trial activated wrong branch counts");
    }
    const int expected_routes = 4 * config.groups;
    if (result.metrics.route_requests != expected_routes ||
        result.metrics.route_arrivals != expected_routes) {
        throw std::logic_error("parallel trial completed with unexpected routing counts");
    }
    if (mode == TrialMode::StaticBatch &&
        (result.metrics.batch_plans != 1 ||
         result.metrics.planned_route_steps !=
             static_cast<std::size_t>(result.metrics.replayed_route_steps))) {
        throw std::logic_error("static trial did not replay its complete terminal plan");
    }
    if (whole_batch && (result.metrics.batch_plans != 2 ||
                        result.replayed_batch_cycles != result.metrics.steps)) {
        throw std::logic_error("whole-batch trial did not execute two complete plans");
    }
    return result;
}

struct RunCounts {
    int complete = 0;
    int timeout = 0;
    int failed = 0;
};

void checkTrialTimeline(const TrialResult& trial, int groups, int outputs, TrialMode mode);

void checkGroupTimeline(const TrialResult& trial, const std::string& pattern) {
    if (trial.groups.size() != pattern.size()) {
        throw std::logic_error("group timeline is missing groups");
    }
    int last_arrival = 0;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const auto& group = trial.groups[i];
        const auto waits = group.terminalWaitCycles();
        if (group.mix_started <= 0 || group.mix_completed <= group.mix_started ||
            group.detect_started <= group.mix_completed || group.detect_completed <= group.detect_started ||
            group.terminal_dispatched <= group.detect_completed || group.terminal != pattern[i] ||
            !waits || *waits < 0 || group.terminal_arrived < group.terminal_dispatched ||
            (group.terminal_moves > 0 && (group.first_terminal_move < group.terminal_dispatched ||
                                         group.first_terminal_move > group.terminal_arrived))) {
            throw std::logic_error("inconsistent timeline for group " + std::to_string(i + 1));
        }
        last_arrival = std::max(last_arrival, group.terminal_arrived);
    }
    if (last_arrival + 1 != trial.metrics.steps) {
        throw std::logic_error("last terminal arrival disagrees with trial completion");
    }
}

void writeGroupTrace(std::ostream& trace, const TrialResult& trial) {
    for (std::size_t i = 0; i < trial.groups.size(); ++i) {
        const auto& group = trial.groups[i];
        const auto terminal = group.terminal == 'O' ? "output" : "waste";
        trace << "group " << i + 1 << " mix=" << group.mix_started << ".." << group.mix_completed
              << " detect=" << group.detect_started << ".." << group.detect_completed
              << ' ' << terminal << "_dispatch=" << group.terminal_dispatched
              << ' ' << terminal << "_arrival=" << group.terminal_arrived << '\n';
    }
    trace << "complete steps=" << trial.metrics.steps << '\n';
}

int runTableIiiPilot(const char* input_path, const char* trace_path) {
    const auto pilot = readTableIiiPilot(input_path);
    std::error_code path_error;
    if (std::filesystem::equivalent(input_path, trace_path, path_error)) {
        throw std::invalid_argument("pilot input and trace must be different files");
    }
    std::ofstream trace(trace_path);
    if (!trace) throw std::runtime_error("cannot create Table III trace");
    std::vector<std::string> outcomes;
    for (const char branch : pilot.pattern) outcomes.emplace_back(branch == 'O' ? "output" : "waste");
    const auto trial = runTrial(pilot.chip, outcomes, TrialMode::Immediate,
                                dmf::CostFieldMode::WaitForLatest, &trace, &pilot.settings, true);
    if (!trial.failure.empty()) {
        throw std::runtime_error("runtime_error after_step=" + std::to_string(trial.metrics.steps) + ": " + trial.failure);
    }
    if (!trial.timeout.empty()) {
        throw std::runtime_error("step_limit after_step=" + std::to_string(trial.metrics.steps) + ": " + trial.timeout);
    }
    checkGroupTimeline(trial, pilot.pattern);
    writeGroupTrace(trace, trial);
    trace.close();
    if (!trace) throw std::runtime_error("cannot write Table III trace");
    std::cout << "Table III C++ pilot complete, steps=" << trial.metrics.steps << '\n';
    return 0;
}

std::string outcomePattern(const std::vector<std::string>& outcomes) {
    std::string pattern;
    for (const auto& outcome : outcomes) pattern += outcome == "output" ? 'O' : 'W';
    return pattern;
}

TrialResult runTableIvTrial(const ParallelCase& config, const std::vector<std::string>& outcomes,
                            const char* trace_path) {
    const TrialSettings settings{config.outputPort()};
    std::ofstream trace;
    if (trace_path) {
        trace.open(trace_path);
        if (!trace) throw std::runtime_error("cannot create Table IV trace");
        trace << "board=" << config.chip_side << " droplet_side=" << config.droplet_side
              << " clearance=1 output=(" << settings.output_port.x << ',' << settings.output_port.y
              << ") mix_cycles=" << settings.mix_cycles << " detect_cycles=" << settings.detect_cycles << '\n';
    }
    auto trial = runTrial(config, outcomes, TrialMode::Immediate,
                          dmf::CostFieldMode::WaitForLatest, trace_path ? &trace : nullptr,
                          &settings, true);
    const bool complete = trial.failure.empty() && trial.timeout.empty();
    if (complete) checkGroupTimeline(trial, outcomePattern(outcomes));
    if (trace_path) {
        if (complete) {
            writeGroupTrace(trace, trial);
        } else {
            trace << "incomplete steps=" << trial.metrics.steps << ' '
                  << (trial.failure.empty() ? trial.timeout : trial.failure) << '\n';
        }
        trace.close();
        if (!trace) throw std::runtime_error("cannot write Table IV trace");
    }
    return trial;
}

std::vector<std::string> tableIvOutcomes(std::string_view pattern, int groups) {
    if (pattern.size() != static_cast<std::size_t>(groups) ||
        pattern.find_first_not_of("OW") != std::string_view::npos) {
        throw std::invalid_argument("expected one O/W letter per Table IV group");
    }
    std::vector<std::string> outcomes;
    for (const char branch : pattern) outcomes.emplace_back(branch == 'O' ? "output" : "waste");
    return outcomes;
}

int runTableIvPilot(const char* trace_path, std::string_view pattern) {
    const auto trial = runTableIvTrial(tableIvCase(2), tableIvOutcomes(pattern, group_count), trace_path);
    if (!trial.failure.empty() || !trial.timeout.empty()) {
        throw std::runtime_error("after_step=" + std::to_string(trial.metrics.steps) + ": " +
                                 (trial.failure.empty() ? trial.timeout : trial.failure));
    }
    std::cout << "Table IV pilot complete, steps=" << trial.metrics.steps
              << ", outputs=" << trial.milestones.output_arrivals;
    if (!trace_path) {
        const auto mean_ms = static_cast<double>(trial.metrics.loop_microseconds) /
                             (1000.0 * trial.metrics.steps);
        std::cout << ", mean_loop_ms=" << std::fixed << std::setprecision(4) << mean_ms;
    }
    std::cout << '\n';
    return 0;
}

int writeTableIvResult(const TrialResult& trial, std::string_view pattern, const char* trace_path) {
    int last_arrival = 0;
    int waste_arrivals = 0;
    for (const auto& group : trial.groups) {
        last_arrival = std::max(last_arrival, group.terminal_arrived);
        if (group.terminal == 'W' && group.terminal_arrived != 0) ++waste_arrivals;
    }
    const char* status = !trial.failure.empty() ? "failed" : !trial.timeout.empty() ? "timeout" : "complete";
    std::cout << "pattern=" << pattern << " status=" << status
              << " steps=" << trial.metrics.steps << " output_arrivals=" << trial.milestones.output_arrivals
              << " waste_arrivals=" << waste_arrivals << " last_detect=" << trial.milestones.last_detect
              << " last_arrival=" << last_arrival;
    if (pattern.size() != group_count) {
        std::cout << " route_requests=" << trial.metrics.route_requests
                  << " route_arrivals=" << trial.metrics.route_arrivals;
    }
    if (!trace_path) std::cout << " loop_us=" << trial.metrics.loop_microseconds;
    std::cout << '\n';
    if (!trial.failure.empty() || !trial.timeout.empty()) {
        std::cerr << (trial.failure.empty() ? trial.timeout : trial.failure) << '\n';
        return 1;
    }
    return 0;
}

int runTableIvScenario(const ParallelCase& config, std::string_view scenario_arg,
                       std::string_view seed_arg, const char* trace_path) {
    int scenario = 0;
    unsigned seed = 0;
    const auto scenario_end = scenario_arg.data() + scenario_arg.size();
    const auto seed_end = seed_arg.data() + seed_arg.size();
    const auto parsed_scenario = std::from_chars(scenario_arg.data(), scenario_end, scenario);
    const auto parsed_seed = std::from_chars(seed_arg.data(), seed_end, seed);
    if (parsed_scenario.ec != std::errc{} || parsed_scenario.ptr != scenario_end ||
        scenario < 1 || scenario > static_cast<int>(output_probabilities.size()) ||
        parsed_seed.ec != std::errc{} || parsed_seed.ptr != seed_end) {
        throw std::invalid_argument("expected scenario 1..4 and an unsigned integer seed");
    }
    const auto probability = output_probabilities.at(scenario - 1);
    const auto outcomes = outcomesFor(config, probability, seed);
    const auto trial = runTableIvTrial(config, outcomes, trace_path);
    if (config.groups != group_count) {
        std::cout << "groups=" << config.groups << " board=" << config.chip_side
                  << " droplet_side=" << config.droplet_side << ' ';
    }
    std::cout << "scenario=" << scenario << " output_percent=" << probability << " seed=" << seed << ' ';
    return writeTableIvResult(trial, outcomePattern(outcomes), trace_path);
}

int runTableIvPattern(std::string_view side, std::string_view pattern, const char* trace_path) {
    if (side != "2" && side != "3") {
        throw std::invalid_argument("expected a droplet side of 2 or 3");
    }
    if (pattern.size() != group_count && pattern.size() != 15 && pattern.size() != 25) {
        throw std::invalid_argument("expected a Table IV pattern of length 9, 15 or 25");
    }
    const auto config = tableIvCase(side == "2" ? 2 : 3, static_cast<int>(pattern.size()));
    const auto trial = runTableIvTrial(config, tableIvOutcomes(pattern, config.groups), trace_path);
    std::cout << "board=" << config.chip_side << " droplet_side=" << config.droplet_side << ' ';
    return writeTableIvResult(trial, pattern, trace_path);
}

void writeGroupRows(std::ostream& out, const std::string& input_key, const std::string& pattern,
                    const char* status, const std::vector<dmf::paper::GroupTiming>& groups) {
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const auto group = i < groups.size() ? groups[i] : dmf::paper::GroupTiming{};
        out << input_key << ',' << status << ',' << i + 1 << ',' << pattern[i] << ',';
        if (group.terminal != '\0') out << group.terminal;
        out << ',' << group.mix_started << ',' << group.mix_completed
            << ',' << group.detect_started << ',' << group.detect_completed
            << ',' << group.terminal_dispatched << ',';
        if (group.terminal_dispatched != 0) out << group.terminal_dispatched - group.detect_completed;
        out << ',' << group.first_terminal_move << ',' << group.terminal_arrived
            << ',' << group.terminal_moves << ',';
        if (const auto waits = group.terminalWaitCycles()) out << *waits;
        out << '\n';
    }
}

RunCounts runExperiments(std::ostream& out, const ParallelCase& config, TrialSuite suite,
                         std::ostream* group_output = nullptr) {
    RunCounts counts;
    const bool compare_batch = suite == TrialSuite::CompareBatch;
    std::vector<TrialMode> modes{TrialMode::Immediate, TrialMode::AfterBatch};
    if (suite == TrialSuite::CompareTerminal) modes.push_back(TrialMode::StaticBatch);
    if (compare_batch) modes.push_back(TrialMode::BatchPlan);
    const TrialSettings settings{config.outputPort()};
    out << "chip_side,groups,scenario,output_probability,seed,outcome_pattern,realized_outputs,mode,status,"
           "steps,route_requests,route_arrivals,throughput,plan_step_total_us,"
           "loop_total_us,detour_searches,synchronous_field_refreshes,batch_planning_us,"
           "replay_us,batch_plans,planned_route_steps,replayed_route_steps,";
    if (compare_batch) {
        out << "first_detect_step,last_detect_step,first_terminal_dispatch_step,"
               "first_terminal_move_step,first_output_move_step,last_output_arrival_step,"
               "replayed_batch_cycles,";
    }
    out << "error\n";
    if (group_output) {
        *group_output << "groups,scenario,seed,mode,status,group,expected_terminal,actual_terminal,"
                         "mix_started_step,mix_completed_step,detect_started_step,detect_completed_step,"
                         "terminal_dispatch_step,detect_to_dispatch_steps,first_terminal_move_step,"
                         "terminal_arrival_step,terminal_move_count,terminal_wait_cycles\n";
    }
    out << std::fixed << std::setprecision(6);
    for (int scenario = 0; scenario < (suite == TrialSuite::ScenarioOne ? 1 : 4); ++scenario) {
        for (int repeat = 0; repeat < 5; ++repeat) {
            const unsigned seed = 1400U + static_cast<unsigned>(100 * scenario + repeat);
            const auto outcomes = outcomesFor(config, output_probabilities[scenario], seed);
            const int realized = static_cast<int>(std::count(outcomes.begin(),
                                                             outcomes.end(), "output"));
            const auto pattern = outcomePattern(outcomes);
            for (const auto mode : modes) {
                std::string group_key;
                if (group_output) {
                    group_key = std::to_string(config.groups) + ',' + std::to_string(scenario + 1) +
                                ',' + std::to_string(seed) + ',' + modeName(mode);
                }
                out << config.chip_side << ',' << config.groups << ',' << scenario + 1
                    << ',' << output_probabilities[scenario] << ',' << seed
                    << ',' << pattern << ',' << realized << ','
                    << modeName(mode) << ',';
                try {
                    const auto trial = compare_batch
                        ? runTrial(config, outcomes, mode, dmf::CostFieldMode::WaitForLatest,
                                   nullptr, &settings, group_output != nullptr)
                        : runTrial(config, outcomes, mode);
                    const auto& result = trial.metrics;
                    const char* status = "complete";
                    if (!trial.failure.empty()) {
                        ++counts.failed;
                        status = "failed";
                    } else if (!trial.timeout.empty()) {
                        ++counts.timeout;
                        status = "timeout";
                    } else {
                        if (compare_batch) checkTrialTimeline(trial, config.groups, realized, mode);
                        if (group_output) checkGroupTimeline(trial, pattern);
                        ++counts.complete;
                    }
                    out << status << ','
                        << result.steps << ',' << result.route_requests
                        << ',' << result.route_arrivals << ','
                        << result.routingThroughput() << ','
                        << result.routing_microseconds << ',' << result.loop_microseconds
                        << ',' << trial.detour_searches
                        << ',' << trial.synchronous_field_refreshes
                        << ',' << result.batch_planning_microseconds << ',' << result.replay_microseconds
                        << ',' << result.batch_plans << ',' << result.planned_route_steps
                        << ',' << result.replayed_route_steps;
                    if (compare_batch) {
                        const auto& time = trial.milestones;
                        out << ',' << time.first_detect << ',' << time.last_detect
                            << ',' << time.first_terminal_dispatch << ',' << time.first_terminal_move
                            << ',' << time.first_output_move
                            << ',' << time.last_output_arrival << ',' << trial.replayed_batch_cycles;
                    }
                    out << ',' << csvText(trial.failure.empty() ? trial.timeout : trial.failure) << '\n';
                    if (group_output) {
                        writeGroupRows(*group_output, group_key, pattern, status, trial.groups);
                    }
                } catch (const std::exception& error) {
                    ++counts.failed;
                    out << "failed" << std::string(compare_batch ? 21 : 14, ',')
                        << csvText(error.what()) << '\n';
                    if (group_output) writeGroupRows(*group_output, group_key, pattern, "failed", {});
                }
            }
        }
    }
    return counts;
}

void checkOutputSeparation(const ParallelCase& config, dmf::Point output) {
    for (const auto& entry : sourcePorts(config)) {
        const auto inlet = entry.second;
        if (std::max(std::abs(output.x - inlet.x), std::abs(output.y - inlet.y)) < 2) {
            throw std::logic_error("sensitivity output port is too close to an inlet");
        }
    }
}

void checkTrialTimeline(const TrialResult& trial, int groups, int outputs,
                        TrialMode mode) {
    const auto& time = trial.milestones;
    const int release_after = mode == TrialMode::Immediate ?
        time.first_detect : time.last_detect;
    if (time.completed_detections != groups || time.output_arrivals != outputs ||
        time.first_detect <= 0 || time.last_detect < time.first_detect) {
        throw std::logic_error("trial timeline has missing detections or output arrivals");
    }
    if (time.first_terminal_dispatch <= release_after ||
        time.first_terminal_move < time.first_terminal_dispatch) {
        throw std::logic_error("trial released a terminal task before its detection barrier");
    }
    if (outputs > 0 &&
        (time.first_output_move <= release_after ||
         time.last_output_arrival < time.first_output_move ||
         time.last_output_arrival >= trial.metrics.steps ||
         (outputs == groups && time.last_output_arrival + 1 != trial.metrics.steps))) {
        throw std::logic_error("trial timeline has out-of-order output events");
    }
}

int runParameterTrials(const std::string& path, const std::vector<CalibrationCase>& profiles,
                       int repeats, bool include_waste_port = false) {
    std::ofstream out(path);
    if (!out) {
        std::cerr << "cannot create " << path << '\n';
        return 1;
    }
    out << "profile,repeat,chip_side,groups,output_x,output_y,mix_cycles,detect_cycles,mode,status,"
           "steps,first_detect_step,last_detect_step,first_output_move_step,last_output_arrival_step,"
           "route_requests,route_arrivals,error";
    if (include_waste_port) out << ",waste_x,waste_y";
    out << '\n';
    RunCounts counts;
    for (const auto& profile : profiles) {
        const auto& config = profile.chip;
        std::vector<std::string> outcomes;
        for (const char branch : profile.branches) {
            outcomes.emplace_back(branch == 'O' ? "output" : "waste");
        }
        const int outputs = static_cast<int>(std::count(profile.branches.begin(),
                                                       profile.branches.end(), 'O'));
        for (int repeat = 1; repeat <= repeats; ++repeat) {
            for (const auto mode : {TrialMode::Immediate,
                                    TrialMode::StaticBatch}) {
                const auto& s = profile.settings;
                out << profile.name << ',' << repeat << ',' << config.chip_side << ',' << config.groups
                    << ',' << s.output_port.x << ',' << s.output_port.y << ',' << s.mix_cycles
                    << ',' << s.detect_cycles << ',' << modeName(mode) << ',';
                try {
                    const auto trial = runTrial(config, outcomes, mode, dmf::CostFieldMode::Asynchronous,
                                                nullptr, &s);
                    const char* status = "complete";
                    if (!trial.failure.empty()) {
                        status = "failed";
                        ++counts.failed;
                    } else if (!trial.timeout.empty()) {
                        status = "timeout";
                        ++counts.timeout;
                    } else {
                        checkTrialTimeline(trial, config.groups, outputs, mode);
                        ++counts.complete;
                    }
                    const auto& time = trial.milestones;
                    out << status << ','
                        << trial.metrics.steps << ',' << time.first_detect << ',' << time.last_detect
                        << ',' << time.first_output_move << ',' << time.last_output_arrival
                        << ',' << trial.metrics.route_requests << ',' << trial.metrics.route_arrivals
                        << ',' << csvText(trial.failure.empty() ? trial.timeout : trial.failure);
                } catch (const std::exception& error) {
                    ++counts.failed;
                    out << "failed,,,,,,,," << csvText(error.what());
                }
                if (include_waste_port) {
                    const auto waste = s.waste_port.value_or(config.wastePort());
                    out << ',' << waste.x << ',' << waste.y;
                }
                out << '\n';
            }
        }
    }
    out.close();
    if (!out) {
        std::cerr << "cannot write " << path << '\n';
        return 1;
    }
    std::cout << "wrote " << path << "; complete=" << counts.complete
              << ", timeout=" << counts.timeout << ", failed=" << counts.failed << '\n';
    return counts.timeout == 0 && counts.failed == 0 ? 0 : 1;
}

int runSensitivity(const std::string& path) {
    const auto config = *dmf::paper::caseForGroups(25);
    const std::string branches(config.groups, 'O');
    const std::vector<CalibrationCase> profiles{
        {"reference", config, {config.outputPort()}, branches},
        {"output_middle", config, {{59, 29}}, branches},
        {"mix_longer", config, {config.outputPort(), 6, 2}, branches},
        {"detect_longer", config, {config.outputPort(), 3, 4}, branches}
    };
    for (const auto& profile : profiles) checkOutputSeparation(config, profile.settings.output_port);
    return runParameterTrials(path, profiles, 5);
}

int runCalibration(int argc, char** argv) {
    if (argc != 4 && argc != 5) {
        std::cerr << "usage: dmf_paper_parallel_experiments --calibrate cases.txt results.csv [repeats]\n";
        return 2;
    }
    int repeats = 5;
    if (argc == 5) {
        const std::string_view value(argv[4]);
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), repeats);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
            repeats < 1 || repeats > 50) {
            std::cerr << "calibration repeats must be between 1 and 50\n";
            return 2;
        }
    }
    try {
        const auto cases = dmf::paper::loadCalibrationCases(argv[2]);
        return runParameterTrials(argv[3], cases, repeats, true);
    } catch (const std::exception& error) {
        std::cerr << "calibration: " << error.what() << '\n';
        return 2;
    }
}

int diagnose(const ParallelCase& config, const std::string& pattern,
             TrialMode mode) {
    if (pattern.size() != static_cast<std::size_t>(config.groups) ||
        pattern.find_first_not_of("OW") != std::string::npos) {
        std::cerr << "diagnostic pattern must contain exactly " << config.groups << " O/W letters\n";
        return 2;
    }
    std::vector<std::string> outcomes;
    for (const char branch : pattern) outcomes.emplace_back(branch == 'O' ? "output" : "waste");
    std::ofstream output("paper_parallel_diagnosis.txt");
    if (!output) {
        std::cerr << "cannot create paper_parallel_diagnosis.txt\n";
        return 1;
    }
    bool all_complete = true;
    for (const auto field_mode : {dmf::CostFieldMode::Asynchronous,
                                  dmf::CostFieldMode::WaitForLatest}) {
        const auto label = field_mode == dmf::CostFieldMode::Asynchronous ? "async" : "fresh";
        std::ostringstream trace;
        trace << "groups=" << config.groups << " pattern=" << pattern
              << " mode=" << modeName(mode)
              << " field_mode=" << label
              << " watched_droplet=" << watched_droplet << '\n';
        std::string result;
        try {
            const auto trial = runTrial(config, outcomes, mode, field_mode, &trace);
            if (trial.timeout.empty()) {
                result = "complete, steps=" + std::to_string(trial.metrics.steps);
            } else {
                all_complete = false;
                result = "timeout: " + trial.timeout;
            }
        } catch (const std::exception& error) {
            all_complete = false;
            result = std::string("failed: ") + error.what();
        }
        output << trace.str() << "result=" << result << "\n\n";
        std::cout << label << ": " << result << '\n';
    }
    if (!output) {
        std::cerr << "cannot write paper_parallel_diagnosis.txt\n";
        return 1;
    }
    std::cout << "trace: paper_parallel_diagnosis.txt\n";
    return all_complete ? 0 : 1;
}

int checkSeed1601() {
    std::vector<std::string> outcomes;
    for (const char branch : std::string_view(regression_pattern)) {
        outcomes.emplace_back(branch == 'O' ? "output" : "waste");
    }
    try {
        const auto trial = runTrial(*dmf::paper::caseForGroups(group_count), outcomes,
                                    TrialMode::Immediate,
                                    dmf::CostFieldMode::WaitForLatest);
        if (!trial.timeout.empty()) throw dmf::ExperimentTimeout(trial.timeout);
        std::cout << "seed 1601 complete, steps=" << trial.metrics.steps << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "seed 1601: " << error.what() << '\n';
        return 1;
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::string_view(argv[1]) == "--table-iv-pilot") {
        if (argc > 4) {
            std::cerr << "usage: dmf_paper_parallel_experiments --table-iv-pilot [TRACE [PATTERN]]\n";
            return 2;
        }
        try {
            return runTableIvPilot(argc >= 3 ? argv[2] : nullptr,
                                   argc == 4 ? std::string(argv[3]) : std::string(group_count, 'O'));
        } catch (const std::exception& error) {
            std::cerr << "Table IV: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--table-iv-scenario") {
        if (argc < 4 || argc > 5) {
            std::cerr << "usage: dmf_paper_parallel_experiments --table-iv-scenario SCENARIO SEED [TRACE]\n";
            return 2;
        }
        try {
            return runTableIvScenario(tableIvCase(2), argv[2], argv[3], argc == 5 ? argv[4] : nullptr);
        } catch (const std::exception& error) {
            std::cerr << "Table IV: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--table-iv-scale") {
        if (argc < 5 || argc > 6) {
            std::cerr << "usage: dmf_paper_parallel_experiments --table-iv-scale GROUPS SCENARIO SEED [TRACE]\n";
            return 2;
        }
        try {
            const std::string_view groups(argv[2]);
            if (groups != "15" && groups != "25") {
                throw std::invalid_argument("expected 15 or 25 groups");
            }
            return runTableIvScenario(tableIvCase(2, groups == "15" ? 15 : 25), argv[3],
                                      argv[4], argc == 6 ? argv[5] : nullptr);
        } catch (const std::exception& error) {
            std::cerr << "Table IV: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--table-iv-pattern") {
        if (argc < 4 || argc > 5) {
            std::cerr << "usage: dmf_paper_parallel_experiments --table-iv-pattern SIDE PATTERN [TRACE]\n";
            return 2;
        }
        try {
            return runTableIvPattern(argv[2], argv[3], argc == 5 ? argv[4] : nullptr);
        } catch (const std::exception& error) {
            std::cerr << "Table IV: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--table-iii-pilot") {
        if (argc != 4) {
            std::cerr << "usage: dmf_paper_parallel_experiments --table-iii-pilot INPUT TRACE\n";
            return 2;
        }
        try {
            return runTableIiiPilot(argv[2], argv[3]);
        } catch (const std::exception& error) {
            std::cerr << "Table III C++ pilot: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--calibrate") return runCalibration(argc, argv);
    if (argc == 2 && std::string_view(argv[1]) == "--check-1601") return checkSeed1601();
    if (argc >= 2 && std::string_view(argv[1]) == "--sensitivity") {
        if (argc <= 3) return runSensitivity(argc == 3 ? argv[2] : "paper_parallel_sensitivity.csv");
        std::cerr << "usage: dmf_paper_parallel_experiments --sensitivity [output.csv]\n";
        return 2;
    }
    int arg = 1;
    auto config = dmf::paper::caseForGroups(group_count);
    if (arg < argc && std::string_view(argv[arg]) == "--groups") {
        if (++arg == argc) {
            std::cerr << "--groups requires a supported group count\n";
            return 2;
        }
        const std::string_view count(argv[arg++]);
        int groups = 0;
        const auto parsed = std::from_chars(count.data(), count.data() + count.size(), groups);
        if (parsed.ec != std::errc{} || parsed.ptr != count.data() + count.size() ||
            !(config = dmf::paper::caseForGroups(groups))) {
            std::cerr << "unsupported group count: " << count << '\n';
            return 2;
        }
    }
    if (arg < argc && std::string_view(argv[arg]) == "--diagnose") {
        ++arg;
        const std::string pattern = arg < argc ? argv[arg++] :
            (config->groups == group_count ? regression_pattern : std::string(config->groups, 'O'));
        auto mode = TrialMode::Immediate;
        if (arg < argc && std::string_view(argv[arg]) == "after_batch") {
            mode = TrialMode::AfterBatch;
            ++arg;
        } else if (arg < argc && std::string_view(argv[arg]) == "static_batch") {
            mode = TrialMode::StaticBatch;
            ++arg;
        }
        if (arg == argc) return diagnose(*config, pattern, mode);
        std::cerr << "usage: dmf_paper_parallel_experiments [--groups N] --diagnose [pattern] [after_batch|static_batch]\n";
        return 2;
    }
    TrialSuite suite = TrialSuite::ScenarioOne;
    std::string suffix = "scenario1.csv";
    if (arg < argc) {
        const std::string_view option(argv[arg]);
        if (option == "--batch-baseline") {
            suite = TrialSuite::CompareBatch;
            suffix = "batch_baseline.csv";
        } else if (option == "--compare") {
            suite = TrialSuite::CompareTerminal;
            suffix = "comparison.csv";
        } else if (option == "--all") {
            suite = TrialSuite::AllScenarios;
            suffix = "trials.csv";
        }
        if (suite != TrialSuite::ScenarioOne) ++arg;
    }
    std::string prefix = "paper_parallel_";
    if (config->groups != group_count) prefix += std::to_string(config->groups) + '_';
    std::string path = prefix + suffix;
    if (arg < argc && std::string_view(argv[arg]).substr(0, 2) != "--") path = argv[arg++];
    const bool capture_groups = suite == TrialSuite::CompareBatch &&
        arg < argc && std::string_view(argv[arg]) == "--group-timeline";
    if (capture_groups) ++arg;
    if (arg != argc) {
        std::cerr << "usage: dmf_paper_parallel_experiments [--groups N] [--all|--compare|--batch-baseline]"
                     " [output.csv] [--group-timeline for --batch-baseline]\n";
        return 2;
    }
    std::ofstream output(path);
    if (!output) {
        std::cerr << "cannot create " << path << '\n';
        return 1;
    }
    std::ofstream group_output;
    const std::string group_path = path + ".groups.csv";
    if (capture_groups) {
        group_output.open(group_path);
        if (!group_output) {
            std::cerr << "cannot create " << group_path << '\n';
            return 1;
        }
    }
    const auto counts = runExperiments(output, *config, suite, capture_groups ? &group_output : nullptr);
    output.close();
    if (capture_groups) group_output.close();
    if (!output || (capture_groups && !group_output)) {
        std::cerr << "failed to write experiment output\n";
        return 1;
    }
    std::cout << "wrote " << path << "; complete=" << counts.complete
              << ", timeout=" << counts.timeout
              << ", failed=" << counts.failed << '\n';
    if (capture_groups) std::cout << "wrote group timelines " << group_path << '\n';
    return counts.timeout == 0 && counts.failed == 0 ? 0 : 1;
}
