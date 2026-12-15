#include "paper_group_timeline.hpp"

#include "paper_parallel_case.hpp"

#include <stdexcept>

namespace dmf::paper {

std::optional<int> GroupTiming::terminalWaitCycles() const {
    if (terminal_arrived == 0) return std::nullopt;
    if (terminal_arrived == terminal_dispatched && terminal_moves == 0) return 0;
    return terminal_arrived - terminal_dispatched + 1 - terminal_moves;
}

GroupTimeline::GroupTimeline(int groups, const DynamicDag& dag, BlockInstanceId start)
    : groups_(groups) {
    for (int group = 0; group < groups; ++group) {
        mixes_.emplace(dag.operationFor(start, mixName(group)), group);
        detections_.emplace(dag.operationFor(start, detectName(group)), group);
    }
}

void GroupTimeline::observe(const StepReport& report, const DynamicDag& dag) {
    for (const auto op : report.started) {
        const auto mix = mixes_.find(op);
        if (mix != mixes_.end()) groups_[mix->second].mix_started = report.step;
        const auto detect = detections_.find(op);
        if (detect != detections_.end()) groups_[detect->second].detect_started = report.step;
    }
    for (const auto& route : report.routing_tasks) {
        const auto terminal = terminal_droplets_.find(route.droplet);
        if (terminal == terminal_droplets_.end()) continue;
        auto& group = groups_[terminal->second];
        const auto type = dag.operationType(route.operation);
        if (group.terminal_dispatched != 0 ||
            (type != OperationType::Output && type != OperationType::Waste)) {
            throw std::logic_error("group output has an invalid terminal dispatch");
        }
        group.terminal = type == OperationType::Output ? 'O' : 'W';
        group.terminal_dispatched = report.step;
    }
    for (std::size_t i = 0; i < report.moves.size(); ++i) {
        const auto& command = report.moves[i];
        const auto terminal = terminal_droplets_.find(command.droplet);
        if (terminal == terminal_droplets_.end()) continue;
        auto& group = groups_[terminal->second];
        if (group.terminal_dispatched == 0 || report.observed.at(i).observed == command.from) continue;
        if (group.first_terminal_move == 0) group.first_terminal_move = report.step;
        ++group.terminal_moves;
    }
    for (const auto& arrival : report.route_arrivals) {
        const auto terminal = terminal_droplets_.find(arrival.droplet);
        if (terminal == terminal_droplets_.end()) continue;
        groups_[terminal->second].terminal_arrived = report.step;
        terminal_droplets_.erase(terminal);
    }
    for (const auto op : report.completed) {
        const auto mix = mixes_.find(op);
        if (mix != mixes_.end()) groups_[mix->second].mix_completed = report.step;
        const auto detect = detections_.find(op);
        if (detect == detections_.end()) continue;
        groups_[detect->second].detect_completed = report.step;
        terminal_droplets_.emplace(dag.operation(op).outputs.at(0), detect->second);
    }
}

}  // namespace dmf::paper
