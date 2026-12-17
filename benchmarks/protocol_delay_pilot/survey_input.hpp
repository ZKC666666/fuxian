#pragma once
#include "stall_observer.hpp"
#include "paper_parallel_case.hpp"
#include <random>

namespace delay_pilot {
struct DecisionSample {
    int step;
    long long ns;
    int leader, waiter, searches, expansions;
};

struct SurveyInput {
    std::map<std::string,dmf::Point> ports;
    dmf::StallObserver* monitor = nullptr;
    int switchAfter = 0;
    dmf::RoutingMode recovery = dmf::RoutingMode::ProtocolPibt;
    dmf::YieldOrder order = dmf::YieldOrder::Independent;
    std::vector<DecisionSample>* decisions = nullptr;
};
}  // namespace delay_pilot
