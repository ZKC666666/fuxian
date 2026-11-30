#include "paper_parallel_case.hpp"
#include "paper_group_timeline.hpp"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void groupsHaveValidInputsAndDistinctOutputs(const dmf::paper::ParallelCase& config) {
    const auto protocol = dmf::paper::makeProtocol(config);
    protocol.validate();
    dmf::DynamicDag dag(protocol);
    dag.activateStart({});
    const auto groups = static_cast<std::size_t>(config.groups);
    check(dag.operationCount() == 4 * config.groups &&
              protocol.block("start").decisions.size() == groups,
          "parallel case has wrong operation or decision count");

    const auto outcomes = dmf::paper::outcomesFor(config, 100, 1400);
    check(outcomes.size() == groups &&
              std::all_of(outcomes.begin(), outcomes.end(),
                          [](const auto& value) { return value == "output"; }),
          "deterministic scenario produced a waste branch");
    const auto feedback = dmf::paper::feedbackFor(outcomes);
    check(feedback.size() == 4 * groups, "completion feedback is missing operations");
    std::vector<int> ids;
    for (const auto& [name, value] : feedback) {
        (void)name;
        ids.insert(ids.end(), value.outputs.begin(), value.outputs.end());
    }
    std::sort(ids.begin(), ids.end());
    check(ids.size() == 4 * groups && ids.front() == 1 && ids.back() == 4 * config.groups &&
              std::adjacent_find(ids.begin(), ids.end()) == ids.end(),
          "two operations generate the same droplet id");
}

void sourcePortsStayOnBoundaryAndSeparated(const dmf::paper::ParallelCase& config) {
    const auto ports = dmf::paper::sourcePorts(config);
    check(ports.size() == 2 * static_cast<std::size_t>(config.groups),
          "each group needs two source ports");
    const int edge = config.chip_side - 1;
    const auto separated = [](dmf::Point a, dmf::Point b) {
        return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)) >= 2;
    };
    for (auto it = ports.begin(); it != ports.end(); ++it) {
        const auto p = it->second;
        check(p.x >= 0 && p.x <= edge && p.y >= 0 && p.y <= edge &&
                  (p.x == 0 || p.x == edge || p.y == 0 || p.y == edge),
              "source port is off the chip boundary");
        check(separated(p, config.outputPort()) && separated(p, config.wastePort()),
              "source port is too close to a terminal");
        for (auto other = std::next(it); other != ports.end(); ++other) {
            const auto q = other->second;
            check(separated(p, q),
                  "source ports violate droplet separation");
        }
    }
}

void groupTimelineCountsWaitAndObservedMoves() {
    dmf::DynamicDag dag(dmf::paper::makeProtocol({30, 4, 1}));
    const auto start = dag.activateStart({});
    dmf::paper::GroupTimeline timeline(1, dag, start);
    const auto finish = [&](dmf::OperationInstanceId op, dmf::DropletId output,
                            std::optional<std::string> outcome = std::nullopt) {
        dag.reserveOperation(op);
        dag.startOperation(op);
        dag.finishOperation(op, {output}, outcome);
        return dag.advanceCycle();
    };
    finish(dag.operationFor(start, dmf::paper::sourceName(0, 'a')), 1);
    finish(dag.operationFor(start, dmf::paper::sourceName(0, 'b')), 2);
    const auto mix = dag.operationFor(start, dmf::paper::mixName(0));
    const auto detect = dag.operationFor(start, dmf::paper::detectName(0));
    finish(mix, 3);
    const auto branch = finish(detect, 4, "output").at(0);
    const auto terminal = dag.operationFor(branch, "finish");

    dmf::StepReport step;
    step.step = 1;
    step.started = {mix};
    timeline.observe(step, dag);
    step = {};
    step.step = 4;
    step.completed = {mix};
    timeline.observe(step, dag);
    step = {};
    step.step = 5;
    step.started = {detect};
    timeline.observe(step, dag);
    step = {};
    step.step = 7;
    step.completed = {detect};
    timeline.observe(step, dag);
    step = {};
    step.step = 10;
    step.routing_tasks = {{terminal, 4, {4, 4}, 0}};
    step.moves = {{4, {2, 4}, {3, 4}}};
    step.observed = {{4, {2, 4}}};
    timeline.observe(step, dag);
    check(timeline.groups().front().first_terminal_move == 0 &&
              !timeline.groups().front().terminalWaitCycles(),
          "failed movement or unfinished route was counted as progress");
    step.routing_tasks.clear();
    step.step = 11;
    step.observed = {{4, {3, 4}}};
    timeline.observe(step, dag);
    step.step = 12;
    step.moves = {{4, {3, 4}, {3, 4}}};
    timeline.observe(step, dag);
    step.step = 13;
    step.moves = {{4, {3, 4}, {4, 4}}};
    step.observed = {{4, {4, 4}}};
    step.route_arrivals = {{terminal, 4}};
    timeline.observe(step, dag);
    const auto& group = timeline.groups().front();
    check(group.mix_started == 1 && group.mix_completed == 4 &&
              group.detect_started == 5 && group.detect_completed == 7 &&
              group.terminal == 'O' && group.terminal_dispatched == 10 &&
              group.first_terminal_move == 11 && group.terminal_arrived == 13 &&
              group.terminal_moves == 2 && group.terminalWaitCycles() == 2,
          "group timeline disagrees with the hand-counted wait and movement cycles");
    dmf::paper::GroupTiming immediate;
    immediate.terminal_dispatched = immediate.terminal_arrived = 10;
    check(immediate.terminalWaitCycles() == 0, "an immediate arrival was counted as a wait");
}

}  // namespace

int main() {
    groupTimelineCountsWaitAndObservedMoves();
    for (const int groups : {9, 15, 25}) {
        const auto config = dmf::paper::caseForGroups(groups);
        check(config && config->groups == groups, "missing paper scale");
        groupsHaveValidInputsAndDistinctOutputs(*config);
        sourcePortsStayOnBoundaryAndSeparated(*config);
        dmf::VirtualChip chip(config->modules_per_side, config->modules_per_side, 3,
                             config->chip_side, config->chip_side);
        const auto last = chip.nearestFree({{chip.width() - 1, chip.height() - 1}}, {3, 3, 1});
        const int expected_center = groups == 9 ? 22 : 52;
        check(last && last->center() == dmf::Point{expected_center, expected_center},
              "unexpected module at lower right of chip");
    }
}
