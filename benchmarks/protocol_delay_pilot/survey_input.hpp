#pragma once
#include "stall_observer.hpp"
#include "paper_parallel_case.hpp"
#include <random>

namespace delay_pilot {
struct SurveyInput {
    std::map<std::string,dmf::Point> ports;
    dmf::StallObserver* monitor = nullptr;
    int switchAfter = 0;
    dmf::RoutingMode recovery = dmf::RoutingMode::ProtocolPibt;
};
}  // namespace delay_pilot
