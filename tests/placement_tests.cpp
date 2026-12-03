#include "dmf/upper_layer.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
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

void explicitChipBoundsKeepModulesInside() {
    dmf::VirtualChip chip(4, 4, 3, 30, 30);
    check(chip.width() == 30 && chip.height() == 30 &&
              chip.contains({29, 29}) && !chip.contains({30, 29}),
          "explicit electrode bounds are wrong");
    const auto module = chip.nearestFree({{29, 29}}, {3, 3});
    check(module && module->top_left == dmf::Point{21, 21} &&
              chip.contains({module->top_left.x + 2, module->top_left.y + 2}),
          "module is outside the explicit chip");
    check(dmf::VirtualChip(4, 4).width() == 27,
          "explicit bounds changed legacy chip dimensions");
    rejects<std::invalid_argument>([] { dmf::VirtualChip(4, 4, 3, 26, 30); },
                                   "chip accepted a clipped module grid");
}

dmf::Protocol mixThenDetect() {
    using dmf::InputRef;
    using dmf::OperationType;
    dmf::BlockSpec block{
        "start", 2,
        {{"mix", OperationType::Mix, {InputRef::entry(0), InputRef::entry(1)}, 1},
         {"detect", OperationType::Detect, {InputRef::output("mix")}, 1}},
        {}};
    return {"start", {{"start", std::move(block)}}};
}

void operationWaitsForBothArrivals() {
    dmf::DynamicDag dag(mixThenDetect());
    const auto block = dag.activateStart({1, 2});
    const auto mix = dag.operationFor(block, "mix");
    dmf::DropletPositions positions{{1, {0, 4}}, {2, {2, 4}}};
    dmf::UpperLayer upper(dag, dmf::VirtualChip(2, 1),
                          {{dmf::OperationType::Mix, {3, 3}},
                           {dmf::OperationType::Detect, {3, 3}}},
                          positions);

    const auto tasks = upper.placeReadyOperations();
    check(tasks.size() == 2 && upper.moduleFor(mix).id == 1,
          "mix was not placed in the nearest module");
    check(tasks[0].target == dmf::Point{3, 4} && tasks[1].target == dmf::Point{5, 4},
          "mix routing targets are wrong");
    check(dag.operation(mix).state == dmf::OperationState::Placed &&
              upper.activeBlockages().empty(),
          "placement was treated as active execution");
    rejects<std::logic_error>([&] { upper.finishOperation(mix, {3}); },
                              "operation finished before its droplets arrived");
    rejects<std::logic_error>([&] { upper.reportArrival(mix, 1); },
                              "arrival was accepted before the droplet reached its target");
    positions[1] = tasks[0].target;
    check(!upper.reportArrival(mix, 1) && !upper.reportArrival(mix, 1),
          "one droplet or duplicate feedback started the operation");
    check(dag.operation(mix).state == dmf::OperationState::Placed,
          "operation started after only one arrival");
    positions[2] = tasks[1].target;
    check(upper.reportArrival(mix, 2) &&
              dag.operation(mix).state == dmf::OperationState::Running &&
              upper.activeBlockages().size() == 1,
          "operation did not start or block its module after both arrivals");

    upper.finishOperation(mix, {3});
    check(upper.activeBlockages().empty() && !upper.hasPlacement(mix) &&
              upper.positionOf(3) == dmf::Point{4, 4},
          "module or output position was not updated after completion");
    dag.advanceCycle();
    const auto detect = dag.operationFor(block, "detect");
    const auto detect_tasks = upper.placeReadyOperations();
    check(detect_tasks.size() == 1 && detect_tasks[0].droplet == 3 &&
              upper.moduleFor(detect).id == 1,
          "detect did not use the newly available droplet and free module");
    positions[3] = detect_tasks[0].target;
    check(upper.reportArrival(detect, 3), "detect did not start on arrival");
    upper.finishOperation(detect, {4});
    dag.advanceCycle();
    check(dag.allDone(), "mix and detect sequence did not complete");
}

void occupiedModuleDefersAnotherOperation() {
    using dmf::InputRef;
    using dmf::OperationType;
    dmf::BlockSpec block{
        "start", 4,
        {{"first", OperationType::Mix, {InputRef::entry(0), InputRef::entry(1)}, 1},
         {"second", OperationType::Mix, {InputRef::entry(2), InputRef::entry(3)}, 1}},
        {}};
    dmf::DynamicDag dag({"start", {{"start", std::move(block)}}});
    const auto start = dag.activateStart({1, 2, 3, 4});
    const auto first = dag.operationFor(start, "first");
    const auto second = dag.operationFor(start, "second");
    dmf::DropletPositions positions{{1, {0, 1}}, {2, {0, 3}},
                                    {3, {1, 0}}, {4, {3, 0}}};
    dmf::UpperLayer upper(dag, dmf::VirtualChip(1, 1),
                          {{OperationType::Mix, {3, 3}}},
                          positions);

    const auto tasks = upper.placeReadyOperations();
    check(tasks.size() == 2 && upper.hasPlacement(first) &&
              !upper.hasPlacement(second),
          "one module accepted two simultaneous reservations");
    check(dag.operation(second).state == dmf::OperationState::Waiting,
          "operation without a free module stopped waiting");
    positions[1] = tasks[0].target;
    positions[2] = tasks[1].target;
    upper.reportArrival(first, 1);
    upper.reportArrival(first, 2);
    upper.finishOperation(first, {5});
    check(upper.placeReadyOperations().size() == 2 && upper.hasPlacement(second),
          "waiting operation was not placed after the module was released");
}

void sharedDropletIsReservedOnce() {
    using dmf::InputRef;
    using dmf::OperationType;
    dmf::BlockSpec start_block{
        "start", 1, {{"first", OperationType::Detect, {InputRef::entry(0)}, 1}}, {}};
    dmf::BlockSpec next_block{
        "next", 1, {{"second", OperationType::Detect, {InputRef::entry(0)}, 1}}, {}};
    dmf::DynamicDag dag({"start", {{"start", std::move(start_block)},
                                    {"next", std::move(next_block)}}});
    const auto start = dag.activateStart({1});
    const auto next = dag.activateReadyBlock("next", {1});
    const auto first = dag.operationFor(start, "first");
    const auto second = dag.operationFor(next, "second");
    dmf::DropletPositions positions{{1, {0, 4}}};
    dmf::UpperLayer upper(dag, dmf::VirtualChip(2, 1),
                          {{OperationType::Detect, {3, 3}}}, positions);

    check(upper.placeReadyOperations().size() == 1 && upper.hasPlacement(first) &&
              !upper.hasPlacement(second) && dag.inputsIfReady(second) == std::nullopt,
          "one droplet was assigned to two operations");
}

void failedFeedbackKeepsPlacement() {
    dmf::DynamicDag dag(mixThenDetect());
    const auto start = dag.activateStart({1, 2});
    const auto mix = dag.operationFor(start, "mix");
    dmf::DropletPositions positions{{1, {0, 4}}, {2, {2, 4}}};
    dmf::UpperLayer upper(dag, dmf::VirtualChip(1, 1),
                          {{dmf::OperationType::Mix, {3, 3}}},
                          positions);
    const auto tasks = upper.placeReadyOperations();
    rejects<std::invalid_argument>([&] { upper.reportArrival(mix, 99); },
                                   "unrelated droplet arrival was accepted");
    positions[1] = tasks[0].target;
    positions[2] = tasks[1].target;
    upper.reportArrival(mix, 1);
    upper.reportArrival(mix, 2);
    rejects<std::invalid_argument>([&] { upper.finishOperation(mix, {1}); },
                                   "reused output droplet id was accepted");
    check(upper.hasPlacement(mix) && upper.activeBlockages().size() == 1 &&
              dag.operation(mix).state == dmf::OperationState::Running,
          "invalid completion feedback released an active module");
}

void nearestTieUsesStableOrder() {
    dmf::VirtualChip chip(2, 1);
    const auto chosen = chip.nearestFree({{7, 4}}, {3, 3});
    check(chosen && chosen->id == 1, "equal-distance tie was not deterministic");
    chip.reserve(1, 10);
    check(chip.nearestFree({{7, 4}}, {3, 3})->id == 2,
          "reserved module was selected again");
}

void occupiedLocationDelaysOperationStart() {
    dmf::DynamicDag dag(mixThenDetect());
    const auto start = dag.activateStart({1, 2});
    const auto mix = dag.operationFor(start, "mix");
    dmf::DropletPositions positions{{1, {0, 4}}, {2, {2, 4}}, {99, {4, 4}}};
    dmf::UpperLayer upper(dag, dmf::VirtualChip(1, 1),
                          {{dmf::OperationType::Mix, {3, 3}}}, positions);
    const auto tasks = upper.placeReadyOperations();
    positions[1] = tasks[0].target;
    positions[2] = tasks[1].target;
    check(!upper.reportArrival(mix, 1) && !upper.reportArrival(mix, 2) &&
              upper.activeBlockages().empty(),
          "operation started while another droplet occupied its module");
    positions[99] = {8, 4};
    const auto started = upper.tryStartPlacedOperations();
    check(started.size() == 1 && started[0] == mix &&
              upper.activeBlockages().size() == 1,
          "operation did not start after the location became clear");
}

void operationDurationMustBePositive() {
    dmf::DynamicDag dag(mixThenDetect());
    dmf::DropletPositions positions{{1, {0, 4}}, {2, {2, 4}}};
    rejects<std::invalid_argument>(
        [&] {
            dmf::UpperLayer upper(dag, dmf::VirtualChip(1, 1),
                                  {{dmf::OperationType::Mix, {3, 3, 0}}}, positions);
        },
        "zero operation duration was accepted");
}

void largeDropletModuleTracksOverlapAndInputSpacing() {
    dmf::DynamicDag dag(mixThenDetect());
    const auto start = dag.activateStart({1, 2});
    const auto mix = dag.operationFor(start, "mix");
    dmf::DropletPositions positions{{1, {0, 6}}, {2, {0, 10}}, {99, {5, 11}}};
    const dmf::VirtualChip chip(1, 1, 6);
    const std::map<dmf::OperationType, dmf::ModuleProfile> profiles{
        {dmf::OperationType::Mix, {6, 6}}
    };
    rejects<std::invalid_argument>([&] {
        dmf::UpperLayer upper(dag, chip, profiles, positions,
                              {{dmf::OperationType::Output, {17, 0}}}, {}, 2, 2);
    }, "upper layer accepted an Output footprint extending past the board");
    dmf::UpperLayer upper(dag, chip, profiles, positions,
                          {{dmf::OperationType::Output, {16, 0}}}, {}, 2, 2);
    const auto tasks = upper.placeReadyOperations();
    check(tasks.size() == 2 && tasks[0].target == dmf::Point{6, 8} &&
              tasks[1].target == dmf::Point{9, 8},
          "large Mix inputs did not fit with a free electrode between them");
    positions[1] = tasks[0].target;
    positions[2] = tasks[1].target;
    check(!upper.reportArrival(mix, 1) && !upper.reportArrival(mix, 2),
          "operation started while a droplet footprint overlapped its corner");
    positions[99] = {4, 11};
    check(upper.tryStartPlacedOperations() == std::vector<dmf::OperationInstanceId>{mix},
          "cleared large-droplet module did not start");
    upper.finishOperation(mix, {3});
    check(positions.at(3) == dmf::Point{8, 8}, "Mix output footprint was not centered");
}

}  // namespace

int main() {
    try {
        explicitChipBoundsKeepModulesInside();
        operationWaitsForBothArrivals();
        occupiedModuleDefersAnotherOperation();
        sharedDropletIsReservedOnce();
        failedFeedbackKeepsPlacement();
        nearestTieUsesStableOrder();
        occupiedLocationDelaysOperationStart();
        operationDurationMustBePositive();
        largeDropletModuleTracksOverlapAndInputSpacing();
        std::cout << "placement tests: passed\n";
    } catch (const std::exception& error) {
        std::cerr << "placement tests: " << error.what() << '\n';
        return 1;
    }
}
