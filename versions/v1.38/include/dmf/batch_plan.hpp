#pragma once

#include "dmf/execution_loop.hpp"

namespace dmf {

struct PlannedBatchStep {
    int cycle;
    std::vector<RoutingTask> placements;
    std::vector<MoveCommand> moves;
    std::vector<OperationInstanceId> started;
    std::vector<OperationInstanceId> completed;
    std::vector<DropletId> consumed;
    DropletPositions produced;
};

using BatchPlan = std::vector<PlannedBatchStep>;

// The planning DAG can finish a Detect without reading its yet unobserved result.
Protocol batchPlanningProtocol(Protocol protocol);
PlannedBatchStep captureBatchStep(const StepReport& report, const DynamicDag& dag,
                                  const DropletPositions& positions);
void replayBatch(const BatchPlan& plan, DropletPositions& positions,
                 const std::function<void(OperationInstanceId)>& observe_completion = {});
std::vector<BlockInstanceId> releaseBatchBranches(
    const BatchPlan& executed, const Protocol& protocol, DynamicDag& dag,
    const std::map<OperationInstanceId, std::string>& observed_outcomes);

}  // namespace dmf
