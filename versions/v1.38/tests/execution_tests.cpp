#include "dmf/batch_plan.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

bool contains(const std::vector<dmf::OperationInstanceId>& ids,
              dmf::OperationInstanceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

dmf::Protocol parallelProtocol() {
    using dmf::InputRef;
    using dmf::OperationType;
    dmf::BlockSpec block{
        "start", 2,
        {{"near", OperationType::Detect, {InputRef::entry(0)}, 1},
         {"far", OperationType::Detect, {InputRef::entry(1)}, 1}},
        {}};
    return {"start", {{"start", std::move(block)}}};
}

dmf::Protocol dependentProtocol() {
    using dmf::InputRef;
    using dmf::OperationType;
    dmf::BlockSpec block{
        "start", 1,
        {{"first", OperationType::Detect, {InputRef::entry(0)}, 1},
         {"second", OperationType::Detect, {InputRef::output("first")}, 1}},
        {}};
    return {"start", {{"start", std::move(block)}}};
}

void routingContinuesDuringOperation() {
    dmf::DynamicDag dag(parallelProtocol());
    const auto block = dag.activateStart({1, 2});
    const auto near = dag.operationFor(block, "near");
    const auto far = dag.operationFor(block, "far");
    dmf::DropletPositions positions{{1, {4, 4}}, {2, {0, 7}}};
    dmf::VirtualChip chip(2, 1);
    dmf::UpperLayer upper(dag, chip, {{dmf::OperationType::Detect, {3, 3, 3}}},
                          positions);
    dmf::Router router(chip.width(), chip.height(), positions);
    dmf::ExecutionLoop loop(dag, upper, router, [=](int operation) {
        return dmf::CompletionFeedback{{operation == near ? 3 : 4}, std::nullopt};
    });

    const auto first = loop.step();
    check(contains(first.started, near) && !contains(first.started, far),
          "near operation did not start immediately");
    check(first.active_blockages == 1 && !first.moves.empty(),
          "routing did not overlap with an active operation");
    check(dag.operation(far).state == dmf::OperationState::Placed,
          "far operation started before its droplet arrived");
    check(loop.remainingCycles(near) == 3,
          "new operation consumed its duration on the start step");
    for (const auto& move : first.moves) {
        check(!(move.to.x >= 3 && move.to.x <= 5 &&
                move.to.y >= 3 && move.to.y <= 5),
              "routing entered an active module");
    }

    const auto second = loop.step();
    check(second.active_blockages == 1 && !second.moves.empty() &&
              loop.remainingCycles(near) == 2,
          "operation timing stopped routing progress");
    loop.step();
    const auto fourth = loop.step();
    check(contains(fourth.completed, near) && !upper.hasPlacement(near),
          "operation did not release its module after three running steps");
    loop.step();  // The cleared blockage affects the next routing decision.
    router.waitForCostFieldUpdates();
    check(router.costFieldBuilds() >= 2,
          "blockage change did not rebuild a routing cost field");

    int steps = 5;
    bool far_started = false;
    while (!loop.allDone() && steps++ < 100) {
        const auto report = loop.step();
        if (contains(report.started, far)) {
            far_started = true;
            check(loop.remainingCycles(far) == 3,
                  "late arrival reduced the operation duration");
        }
    }
    check(far_started, "far operation never started after arrival");
    check(loop.allDone() && dag.operation(far).state == dmf::OperationState::Completed,
          "far operation did not finish after routing around the blocker");
}

void outputsWaitUntilTheNextStep() {
    dmf::DynamicDag dag(dependentProtocol());
    const auto block = dag.activateStart({1});
    const auto first = dag.operationFor(block, "first");
    const auto second = dag.operationFor(block, "second");
    dmf::DropletPositions positions{{1, {4, 4}}};
    dmf::VirtualChip chip(1, 1);
    dmf::UpperLayer upper(dag, chip, {{dmf::OperationType::Detect, {3, 3, 1}}},
                          positions);
    dmf::Router router(chip.width(), chip.height(), positions);
    dmf::ExecutionLoop loop(dag, upper, router, [=](int operation) {
        return dmf::CompletionFeedback{{operation == first ? 2 : 3}, std::nullopt};
    });

    const auto start = loop.step();
    check(contains(start.started, first) && start.completed.empty(),
          "operation completed on its start step");
    const auto finish = loop.step();
    check(contains(finish.completed, first) && !contains(finish.started, second),
          "dependent operation started before output became available");
    check(dag.operation(second).state == dmf::OperationState::Waiting,
          "dependent operation was prematurely marked ready");
    const auto next = loop.step();
    check(contains(next.started, second), "output was not usable on the next step");
    loop.step();
    check(loop.allDone(), "dependent protocol did not finish");
}

void earlyCompletionReleasesModule() {
    dmf::DynamicDag dag(dependentProtocol());
    const auto block = dag.activateStart({1});
    const auto first = dag.operationFor(block, "first");
    const auto second = dag.operationFor(block, "second");
    dmf::DropletPositions positions{{1, {4, 4}}};
    dmf::VirtualChip chip(1, 1);
    dmf::UpperLayer upper(dag, chip, {{dmf::OperationType::Detect, {3, 3, 5}}},
                          positions);
    dmf::Router router(chip.width(), chip.height(), positions);
    dmf::ExecutionLoop loop(dag, upper, router,
                            [](int) { return dmf::CompletionFeedback{{3}, std::nullopt}; });
    loop.step();
    check(loop.remainingCycles(first) == 5, "early completion test did not start");
    loop.completeEarly(first, {{2}, std::nullopt});
    check(!upper.hasPlacement(first) && upper.activeBlockages().empty(),
          "early completion did not release the module");
    check(dag.operation(second).state == dmf::OperationState::Waiting,
          "early output was usable in the same step");
    check(contains(loop.step().started, second),
          "early output was not usable on the next step");
}

void forcedDetourRecoversFromMovementFailure() {
    dmf::DynamicDag dag(parallelProtocol());
    const auto block = dag.activateStart({1, 2});
    const auto near = dag.operationFor(block, "near");
    const auto far = dag.operationFor(block, "far");
    dmf::DropletPositions positions{{1, {4, 4}}, {2, {0, 4}}};
    dmf::VirtualChip chip(2, 1);
    dmf::UpperLayer upper(dag, chip, {{dmf::OperationType::Detect, {3, 3, 20}}},
                          positions);
    dmf::Router router(chip.width(), chip.height(), positions);
    dmf::ExecutionLoop loop(
        dag, upper, router,
        [=](int operation) {
            return dmf::CompletionFeedback{{operation == near ? 3 : 4}, std::nullopt};
        },
        [](const dmf::MoveCommand& command, int step) {
            return step == 2 && command.droplet == 2 ? command.from : command.to;
        });

    bool detoured = false;
    bool failed_once = false;
    bool resumed = false;
    bool far_started_during_near = false;
    dmf::Point failed_position{};
    int steps = 0;
    while (!loop.allDone() && steps++ < 60) {
        const auto report = loop.step();
        check(report.moves.size() == report.observed.size(),
              "planned and observed movement counts differ");
        for (std::size_t i = 0; i < report.moves.size(); ++i) {
            const auto& command = report.moves[i];
            const auto& feedback = report.observed[i];
            check(feedback.droplet == command.droplet &&
                      positions.at(command.droplet) == feedback.observed,
                  "step report did not show the actual position");
            if (report.step == 2 && command.droplet == 2) {
                failed_once = true;
                failed_position = command.from;
                check(feedback.observed == command.from &&
                          !(command.to == command.from),
                      "injected movement failure did not keep the droplet in place");
            }
            if (report.step == 3 && command.droplet == 2) {
                resumed = command.from == failed_position;
            }
        }
        if (dag.operation(near).state == dmf::OperationState::Running) {
            const auto point = positions.at(2);
            check(!(point.x >= 3 && point.x <= 5 &&
                    point.y >= 3 && point.y <= 5),
                  "routing entered the active near module");
            if (point.y != 4) detoured = true;
        }
        if (contains(report.started, far) &&
            dag.operation(near).state == dmf::OperationState::Running) {
            far_started_during_near = true;
        }
    }
    check(failed_once && resumed && detoured,
          "failure recovery or forced detour was not observed");
    check(far_started_during_near && loop.allDone(),
          "parallel operations did not complete after the detour");
}

void failedFinalMoveDoesNotStartOperation() {
    dmf::DynamicDag dag(dependentProtocol());
    const auto block = dag.activateStart({1});
    const auto first = dag.operationFor(block, "first");
    dmf::DropletPositions positions{{1, {4, 3}}};
    dmf::VirtualChip chip(1, 1);
    dmf::UpperLayer upper(dag, chip, {{dmf::OperationType::Detect, {3, 3, 2}}},
                          positions);
    dmf::Router router(chip.width(), chip.height(), positions);
    dmf::ExecutionLoop loop(
        dag, upper, router,
        [](int) { return dmf::CompletionFeedback{{2}, std::nullopt}; },
        [](const dmf::MoveCommand& command, int step) {
            return step == 1 ? command.from : command.to;
        });

    const auto failed = loop.step();
    check(failed.started.empty() && failed.active_blockages == 0 &&
              positions.at(1) == dmf::Point{4, 3} &&
              dag.operation(first).state == dmf::OperationState::Placed,
          "failed final move was treated as arrival");
    const auto arrived = loop.step();
    check(contains(arrived.started, first) && arrived.active_blockages == 1 &&
              positions.at(1) == dmf::Point{4, 4},
          "operation did not start after observed arrival");
}

std::string planWithDetectionOutcome(const std::string& outcome) {
    using dmf::InputRef;
    using dmf::OperationType;
    const dmf::BlockSpec start{
        "start", 1, {{"detect", OperationType::Detect, {InputRef::entry(0)}, 1}},
        {{"detect", {{"mix", {"merge", {0}}}, {"waste", {"discard", {0}}}}}}};
    const dmf::BlockSpec merge{
        "merge", 1,
        {{"fresh", OperationType::Dispense, {}, 1},
         {"mix", OperationType::Mix, {InputRef::entry(0), InputRef::output("fresh")}, 1},
         {"send", OperationType::Waste, {InputRef::output("mix")}, 0}},
        {}};
    const dmf::BlockSpec discard{
        "discard", 1, {{"send", OperationType::Waste, {InputRef::entry(0)}, 0}}, {}};
    const dmf::Protocol protocol{"start", {{"start", start}, {"merge", merge}, {"discard", discard}}};
    dmf::DynamicDag dag(dmf::batchPlanningProtocol(protocol));
    dag.activateStart({1});
    dmf::DropletPositions planned_positions{{1, {1, 4}}};
    auto executed_positions = planned_positions;
    const dmf::VirtualChip chip(2, 1);
    dmf::UpperLayer upper(
        dag, chip, {{OperationType::Detect, {3, 3, 2}},
                    {OperationType::Dispense, {1, 1, 1}}, {OperationType::Mix, {3, 3, 3}}},
        planned_positions, {{OperationType::Waste, {0, 8}}}, {{"fresh", {14, 4}}});
    dmf::Router router(chip.width(), chip.height(), planned_positions, 2,
                       dmf::CostFieldMode::WaitForLatest);
    dmf::ExecutionLoop loop(dag, upper, router, [&](auto op) -> dmf::CompletionFeedback {
        switch (dag.operationType(op)) {
            case OperationType::Detect: return {{2}, std::nullopt};
            case OperationType::Dispense: return {{3}, std::nullopt};
            case OperationType::Mix: return {{4}, std::nullopt};
            default: return {{}, std::nullopt};
        }
    });
    const auto collect = [&](dmf::BatchPlan& plan) {
        while (!loop.allDone() && plan.size() < 60) {
            const auto report = loop.step();
            check(report.activated_blocks.empty(), "planner activated a branch without feedback");
            plan.push_back(dmf::captureBatchStep(report, dag, planned_positions));
        }
        check(loop.allDone(), "planner did not finish the active batch");
    };
    std::map<dmf::OperationInstanceId, std::string> observed_outcomes;
    dmf::BatchPlan first;
    first.push_back(dmf::captureBatchStep(loop.step(), dag, planned_positions));
    bool early_release_rejected = false;
    try {
        dmf::releaseBatchBranches(first, protocol, dag, observed_outcomes);
    } catch (const std::logic_error&) {
        early_release_rejected = true;
    }
    check(early_release_rejected, "batch accepted an unfinished phase");
    collect(first);
    check(dag.blockCount() == 1 && executed_positions.count(1) == 1,
          "planning changed the executed state or activated the suffix");
    bool missing_feedback_rejected = false;
    try {
        dmf::releaseBatchBranches(first, protocol, dag, observed_outcomes);
    } catch (const std::logic_error&) {
        missing_feedback_rejected = true;
    }
    check(missing_feedback_rejected && dag.blockCount() == 1,
          "a plan released a branch without executed detection feedback");
    dmf::replayBatch(first, executed_positions, [&](auto op) {
        observed_outcomes.emplace(op, outcome);
    });
    check(executed_positions == planned_positions, "first batch replay disagreed with its plan");
    const auto branches = dmf::releaseBatchBranches(first, protocol, dag, observed_outcomes);
    check(branches.size() == 1 && observed_outcomes.size() == 1,
          "execution did not release the selected branch");
    check(dag.blockName(branches.front()) == (outcome == "mix" ? "merge" : "discard"),
          "execution selected the wrong branch");

    dmf::BatchPlan second;
    collect(second);
    check(second.front().cycle == first.back().cycle + 1, "batch boundary changed the cycle count");
    if (outcome == "mix") {
        const auto mix = dag.operationFor(branches.front(), "mix");
        int inputs_placed = 0, start = 0, finish = 0;
        int module_id = 0;
        for (const auto& step : second) {
            for (const auto& task : step.placements) {
                if (task.operation != mix) continue;
                check(task.module_id > 0 && (module_id == 0 || module_id == task.module_id),
                      "Mix inputs were not planned for the same module");
                module_id = task.module_id;
                ++inputs_placed;
            }
            if (contains(step.started, mix)) start = step.cycle;
            if (contains(step.completed, mix)) finish = step.cycle;
        }
        check(inputs_placed == 2 && start > first.back().cycle && finish == start + 3,
              "batch did not schedule, place and time its downstream Mix");
    }
    check(executed_positions.count(2) == 1, "suffix was executed before its plan was complete");
    dmf::replayBatch(second, executed_positions);
    check(executed_positions.empty() && executed_positions == planned_positions,
          "second batch replay left unconsumed droplets");

    std::ostringstream trace;
    for (const auto& step : first) {
        trace << step.cycle << ':';
        for (const auto& place : step.placements) {
            trace << place.module_id << '@' << place.target.x << ',' << place.target.y << ';';
        }
        for (const auto& move : step.moves) {
            trace << move.droplet << '@' << move.from.x << ',' << move.from.y
                  << '>' << move.to.x << ',' << move.to.y << ';';
        }
        for (const auto op : step.started) trace << '+' << op;
        for (const auto op : step.completed) trace << '-' << op;
        trace << '\n';
    }
    return trace.str();
}

}  // namespace

int main() {
    try {
        routingContinuesDuringOperation();
        outputsWaitUntilTheNextStep();
        earlyCompletionReleasesModule();
        forcedDetourRecoversFromMovementFailure();
        failedFinalMoveDoesNotStartOperation();
        check(planWithDetectionOutcome("mix") == planWithDetectionOutcome("waste"),
              "first batch plan changed with a future detection result");
        std::cout << "execution tests: passed\n";
    } catch (const std::exception& error) {
        std::cerr << "execution tests: " << error.what() << '\n';
        return 1;
    }
}
