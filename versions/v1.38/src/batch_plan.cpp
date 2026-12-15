#include "dmf/batch_plan.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>
#include <stdexcept>
#include <utility>

namespace dmf {

Protocol batchPlanningProtocol(Protocol protocol) {
    protocol.validate();
    for (auto& [id, block] : protocol.blocks) {
        (void)id;
        block.decisions.clear();
    }
    return protocol;
}

PlannedBatchStep captureBatchStep(const StepReport& report, const DynamicDag& dag,
                                  const DropletPositions& positions) {
    PlannedBatchStep step{report.step, report.routing_tasks, report.moves,
                          report.started, report.completed, {}, {}};
    for (const auto op : report.completed) {
        const auto& operation = dag.operation(op);
        step.consumed.insert(step.consumed.end(), operation.inputs.begin(), operation.inputs.end());
        for (const auto drop : operation.outputs) step.produced.emplace(drop, positions.at(drop));
    }
    return step;
}

void replayBatch(const BatchPlan& plan, DropletPositions& positions,
                 const std::function<void(OperationInstanceId)>& observe_completion) {
    if (plan.empty()) throw std::invalid_argument("batch plan is empty");
    auto replayed = positions;
    std::set<OperationInstanceId> started;
    std::set<OperationInstanceId> running;
    int cycle = plan.front().cycle;
    for (const auto& step : plan) {
        if (step.cycle != cycle++) throw std::logic_error("batch cycles are not consecutive");
        for (const auto op : step.started) {
            if (!started.insert(op).second) throw std::logic_error("batch started an operation twice");
            running.insert(op);
        }
        for (const auto& move : step.moves) {
            if (!(replayed.at(move.droplet) == move.from) ||
                std::abs(move.to.x - move.from.x) + std::abs(move.to.y - move.from.y) > 1) {
                throw std::logic_error("batch replay did not match planned movement");
            }
            replayed.at(move.droplet) = move.to;
        }
        for (const auto op : step.completed) {
            if (running.erase(op) != 1) throw std::logic_error("batch finished an inactive operation");
        }
        for (const auto drop : step.consumed) {
            if (replayed.erase(drop) != 1) {
                throw std::logic_error("batch replay consumed a missing droplet");
            }
        }
        for (const auto& [drop, point] : step.produced) {
            if (!replayed.emplace(drop, point).second) {
                throw std::logic_error("batch replay produced a duplicate droplet");
            }
        }
        if (observe_completion) {
            for (const auto op : step.completed) observe_completion(op);
        }
    }
    if (!running.empty()) throw std::logic_error("batch ended with unfinished operations");
    positions = std::move(replayed);
}

std::vector<BlockInstanceId> releaseBatchBranches(
    const BatchPlan& executed, const Protocol& protocol, DynamicDag& dag,
    const std::map<OperationInstanceId, std::string>& observed_outcomes) {
    if (executed.empty() || !dag.activatedOperationsComplete()) {
        throw std::logic_error("cannot release branches before batch completion");
    }
    struct BranchInputs {
        std::string block;
        std::vector<DropletId> entries;
    };
    std::vector<BranchInputs> ready;
    for (const auto& step : executed) {
        for (const auto id : step.completed) {
            if (dag.operationType(id) != OperationType::Detect) continue;
            const auto& op = dag.operation(id);
            const auto& decisions = protocol.block(dag.blockName(op.block_instance)).decisions;
            const auto decision = std::find_if(decisions.begin(), decisions.end(),
                [&](const DecisionSpec& spec) { return spec.operation == op.spec_id; });
            if (decision == decisions.end()) continue;
            const auto observed = observed_outcomes.find(id);
            if (observed == observed_outcomes.end()) {
                throw std::logic_error("batch has no executed detection result for " + op.spec_id);
            }
            const auto branch = decision->outcomes.find(observed->second);
            if (branch == decision->outcomes.end()) {
                throw std::invalid_argument("unknown detection result for batch operation " + op.spec_id);
            }
            BranchInputs inputs{branch->second.target_block, {}};
            for (const auto index : branch->second.entry_output_indices) {
                inputs.entries.push_back(op.outputs.at(index));
            }
            ready.push_back(std::move(inputs));
        }
    }
    std::vector<BlockInstanceId> activated;
    for (auto& branch : ready) {
        activated.push_back(dag.activateReadyBlock(branch.block, std::move(branch.entries)));
    }
    return activated;
}

}  // namespace dmf
