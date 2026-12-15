#pragma once

#include "dmf/execution_loop.hpp"

namespace dmf::paper {

struct GroupTiming {
    int mix_started = 0;
    int mix_completed = 0;
    int detect_started = 0;
    int detect_completed = 0;
    char terminal = '\0';
    int terminal_dispatched = 0;
    int first_terminal_move = 0;
    int terminal_arrived = 0;
    int terminal_moves = 0;

    std::optional<int> terminalWaitCycles() const;
};

class GroupTimeline {
public:
    GroupTimeline(int groups, const DynamicDag& dag, BlockInstanceId start);
    void observe(const StepReport& report, const DynamicDag& dag);
    const std::vector<GroupTiming>& groups() const { return groups_; }

private:
    std::vector<GroupTiming> groups_;
    std::map<OperationInstanceId, std::size_t> mixes_;
    std::map<OperationInstanceId, std::size_t> detections_;
    std::map<DropletId, std::size_t> terminal_droplets_;
};

}  // namespace dmf::paper
