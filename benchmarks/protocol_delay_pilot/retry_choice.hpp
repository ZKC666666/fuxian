#pragma once

#include "dmf/router.hpp"

namespace delay_pilot {
inline thread_local bool costPrefix = false;
// Used only by the case46 witness replay between pulses 129 and 135.
inline thread_local const dmf::DropletPositions* witness = nullptr;
// Set only for the next pulse of the retry trial, on the planning thread.
inline thread_local std::optional<dmf::MoveCommand> retry;
inline thread_local bool accepted = false;
inline bool wantsRetry(dmf::DropletId id, dmf::Point current, dmf::Point candidate) {
    if (!retry || retry->droplet != id || !(retry->from == current) || !(retry->to == candidate))
        return false;
    accepted = true;
    return true;
}
}  // namespace delay_pilot
