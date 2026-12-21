#pragma once

#include "dmf/cost_field_updater.hpp"
#include "dmf/pibt.hpp"
#include "dmf/routing_task.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <queue>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace dmf {

struct RouteArrival {
    OperationInstanceId operation;
    DropletId droplet;
};

struct MoveCommand {
    DropletId droplet;
    Point from;
    Point to;
};

struct MoveFeedback {
    DropletId droplet;
    Point observed;
};

using TerminalBatchPlan = std::vector<std::vector<MoveCommand>>;

enum class CostFieldMode { Asynchronous, WaitForLatest };
enum class PairRecoveryMode { OnRepetition, Early, EarlyWithRetry };
enum class RoutingMode { CostField, Pibt, PibtCrossStep, ProtocolPibt, ProtocolSolo, ProtocolCross,
                         ProtocolInherit, ProtocolHybrid, ProtocolEarly, ProtocolCoordinated };

constexpr bool enablesEarlyBypass(RoutingMode mode) {
    return mode == RoutingMode::ProtocolEarly || mode == RoutingMode::ProtocolHybrid;
}

constexpr bool enablesPriorityTransfer(RoutingMode mode) {
    return mode == RoutingMode::ProtocolInherit || mode == RoutingMode::ProtocolCoordinated ||
           mode == RoutingMode::ProtocolHybrid;
}

struct BypassStats {
    int immediate = 0;
    int immediateFound = 0;
    int fallback = 0;
    int fallbackFound = 0;
};

struct PriorityTransfer {
    DropletId root, requester, receiver;
    Point wanted, proposed, baseline;
    int depth;
};
enum class YieldOrder { Independent, LowerFirst, HigherFirst, Reachable };
enum class PibtGate { Eligible, Reserved, SharedTarget, Special };

struct RouteCandidateTrace {
    Point point;
    std::string_view rejection;
    int cost = 0;
    int future_cost = 0;
    bool backtracks = false;
};

struct RouteDecisionTrace {
    DropletId droplet;
    Point from{};
    Point target{};
    Point chosen{};
    std::string_view action{};
    std::uint64_t layout_version = 0;
    std::optional<std::uint64_t> field_version{};
    std::vector<RouteCandidateTrace> candidates{};
};

struct ParkedYieldSearchTrace {
    DropletId parked;
    DropletId blocked;
    Point candidate;
    std::size_t states = 0;
    long long nanoseconds = 0;
    std::string_view outcome;
};

struct CrossStepStats {
    int pair_requests = 0;
    int parked_requests = 0;
    int expansions = 0;
    bool paused = false;
    std::string_view event{};
};

// Cached BFS fields account for the target and its allowed upcoming module.
class Router {
    friend struct StallObserver;
public:
    Router(int width, int height, DropletPositions& positions,
           int minimum_separation = 2,
           CostFieldMode field_mode = CostFieldMode::Asynchronous,
           int droplet_side = 1,
           PairRecoveryMode pair_recovery = PairRecoveryMode::OnRepetition,
           RoutingMode routing_mode = RoutingMode::CostField);

    std::vector<RouteArrival> addTasks(const std::vector<RoutingTask>& tasks);
    void allowParkedYield(DropletId droplet);
    const std::optional<ParkedYieldSearchTrace>& parkedYieldSearch() const { return parked_search_; }
    void setBlockages(const std::vector<VirtualModule>& modules);
    void setUpcomingBlockages(const std::vector<UpcomingBlockage>& modules);
    std::vector<MoveCommand> planStep(RouteDecisionTrace* trace = nullptr);
    TerminalBatchPlan planTerminalBatch(const std::vector<RoutingTask>& tasks) const;
    void replayTerminalStep(const std::vector<MoveCommand>& moves);
    std::vector<RouteArrival> applyFeedback(const std::vector<MoveFeedback>& feedback);
    void recordIdleStep();
    bool hasPreviousClearance(Point point) const;
    void prepareUpcomingCrossings();
    void waitForCostFieldUpdates();  // Explicit barrier for reproducible experiments.

    bool hasTasks() const;
    int minimumSeparation() const { return geometry_.minimumSeparation(); }
    int dropletSide() const { return geometry_.side(); }
    int costFieldBuilds() const { return field_builds_; }
    int asyncFieldSwaps() const { return async_field_swaps_; }
    int staleFieldDecisions() const { return stale_field_decisions_; }
    int detourSearches() const { return detour_searches_; }
    BypassStats bypassStats() const { return bypass_stats_; }
    int pairSearches() const { return pair_searches_; }
    int pairRecoveryFailures() const { return pair_recovery_failures_; }
    int synchronousFieldRefreshes() const { return synchronous_field_refreshes_; }
    bool usedPibtLastStep() const { return used_pibt_; }
    PibtGate lastPibtGate() const { return pibt_gate_; }
    PibtStepStats pibtLastStep() const { return pibt_stats_; }
    const auto& transfersLastStep() const { return transfers_; }
    const CrossStepStats& crossStepLast() const { return cross_stats_; }
    const std::set<int>& activationHolds() const { return activation_holds_; }
    const std::map<DropletId, int>& crossingModules() const {
        return crossing_modules_;
    }
    const std::vector<DropletId>& waitingForCrossing() const {
        return waiting_for_crossing_;
    }
    const std::map<DropletId, Point>& evacuationTargets() const {
        return evacuation_targets_;
    }
    const std::vector<DropletId>& evacuatedLastStep() const {
        return evacuated_last_step_;
    }
    const std::vector<DropletId>& waitingForEvacuation() const {
        return waiting_for_evacuation_;
    }

private:
    struct Occupancy {
        std::vector<DropletId> current;
        std::vector<DropletId> previous;
        std::vector<DropletId> planned;
    };

    struct DetourState {
        int stationary = 0;
        std::uint64_t searchStep = 0;
        bool searchedEarly = false;
        // Two observations of a cycle of up to four moves.
        std::array<Point, 8> history{};
        std::size_t length = 0;
        std::vector<Point> remaining;

        bool observeCycle(Point current);
    };

    struct AnchorBounds {
        Point first;
        Point last;
    };
    int width_;  // Grid of valid top-left anchors, trimmed at the right and bottom.
    int height_;
    DropletGeometry geometry_;
    CostFieldMode field_mode_;
    PairRecoveryMode pair_recovery_mode_;
    RoutingMode routing_mode_;
    DropletPositions& positions_;
    DropletPositions previous_positions_;
    std::map<DropletId, RoutingTask> tasks_;
    std::uint64_t routing_step_ = 0;
    std::map<DropletId, std::uint64_t> pibt_task_start_;
    bool used_pibt_ = false;
    PibtGate pibt_gate_ = PibtGate::Eligible;
    PibtStepStats pibt_stats_;
    class ChainPlanner;
    struct Clearance {
        DropletId requester;
        Point from, wanted, expected;
        int requester_operation, receiver_operation;
        std::uint64_t expires;
    };
    std::map<DropletId,Clearance> clearances_;
    std::vector<PriorityTransfer> transfers_;
    void inheritPriority(std::vector<PibtAgent>& agents);
    void rememberClearance(const PibtAssignment& assigned, const std::vector<PibtAgent>& agents);
    std::map<DropletId, DetourState> detours_;
    BypassStats bypass_stats_;
    bool usesDetours() const;
    bool usesInheritance() const;
    bool blockedByInactive(DropletId droplet, Point target, int region, const Occupancy& occupied) const;
    using PairState = std::array<Point, 4>;  // Two current positions, then two previous positions.
    using DropletPair = std::array<DropletId, 2>;
    YieldOrder yield_order_ = YieldOrder::Independent;
    std::optional<DropletPair> ordered_pair_;
    std::vector<Point> yield_path_;  // Reverse order, target first. Never issued directly.
    bool canLead(DropletId id, const Occupancy& occupied);
    bool selectReachableLeader(DropletPair& pair, const Occupancy& occupied);
    void updateOrderedPair(const Occupancy& occupied);
    using YieldStep = std::array<MoveCommand, 3>;
    using RouteClock = std::chrono::steady_clock;
    using LocalPositions = std::array<Point, 3>;
    using LocalKey = std::array<int, 6>;
    struct CrossSnapshot {
        DropletPositions current;
        DropletPositions previous;
        std::uint64_t layout;
    };
    struct CrossNode {
        LocalPositions current;
        LocalPositions previous;
        int elapsed;
        std::size_t parent;
    };
    struct CrossSearch {
        using Priority = std::tuple<int, int, std::size_t>;
        CrossSnapshot snapshot;
        Occupancy fixed;
        std::vector<CrossNode> nodes;
        std::map<LocalKey, int> best;
        std::priority_queue<Priority, std::vector<Priority>, std::greater<Priority>> frontier;
        DropletId parked_candidate = 0;
        bool clipped = false;
    };
    struct CrossRequest {
        std::array<DropletId, 3> droplets;
        LocalPositions goals;
        std::array<int, 3> limits;
        std::optional<CrossSearch> search{};
        std::deque<YieldStep> steps{};
        bool issued = false;
    };
    std::optional<CrossRequest> cross_request_;
    std::optional<CrossSnapshot> cross_blocked_;
    CrossStepStats cross_stats_;
    struct ParkedYield {
        std::array<DropletId, 3> droplets;
        DropletId blocked;
        Point candidate;
        std::deque<YieldStep> steps{};
        bool issued = false;
    };
    std::map<DropletId, Point> parked_homes_;
    std::optional<ParkedYield> parked_yield_;
    std::optional<ParkedYieldSearchTrace> parked_search_;
    struct PairObservation {
        PairState state;
        bool searched = false;
    };
    std::deque<PairObservation> pair_history_;
    std::deque<std::array<MoveCommand, 2>> pair_plan_;
    std::map<DropletPair, std::uint64_t> pair_retry_after_;
    std::uint64_t pair_tick_ = 0;
    bool pair_step_issued_ = false;
    bool retrying_pair_step_ = false;
    std::vector<int> upcoming_region_;
    std::map<DropletId, int> upcoming_input_owners_;
    std::vector<UpcomingBlockage> upcoming_blockages_;
    std::map<DropletId, int> crossing_modules_;
    std::map<DropletId, std::pair<int, std::deque<Point>>> crossing_paths_;
    std::vector<DropletId> waiting_for_crossing_;
    std::set<int> activation_holds_;
    std::vector<int> open_components_;
    std::map<int, std::vector<int>> future_components_;
    std::map<DropletId, Point> evacuation_targets_;
    std::vector<DropletId> evacuated_last_step_;
    std::vector<DropletId> waiting_for_evacuation_;
    std::vector<unsigned char> blocked_;
    std::vector<std::tuple<int, int, int, int>> blockage_signature_;
    std::vector<std::tuple<int, int, int, int, std::vector<DropletId>>>
        upcoming_signature_;
    std::map<std::pair<int, int>, std::vector<int>> fields_;
    std::map<CostFieldKey, std::uint64_t> field_versions_;
    std::shared_ptr<const CostFieldSnapshot> field_snapshot_;
    CostFieldUpdater field_updater_;
    std::vector<MoveCommand> pending_;
    int field_builds_ = 0;
    int async_field_swaps_ = 0;
    int stale_field_decisions_ = 0;
    int detour_searches_ = 0;
    int pair_searches_ = 0;
    int pair_recovery_failures_ = 0;
    int synchronous_field_refreshes_ = 0;

    bool contains(Point point) const;
    int boardWidth() const { return width_ + (dropletSide() - 1); }
    int boardHeight() const { return height_ + (dropletSide() - 1); }
    AnchorBounds blockedAnchors(const VirtualModule& module) const;
    int index(Point point) const;
    std::array<Point, 4> neighbors(Point point) const;
    Occupancy occupancy() const;
    const char* positionRejection(Point candidate, DropletId droplet,
                                  const Occupancy& occupied) const;
    bool legal(Point candidate, DropletId droplet, const Occupancy& occupied) const;
    bool upcomingBlocks(Point point, int allowed_module) const;
    int upcomingRegion(Point point) const;
    bool needsEvacuation(DropletId droplet, Point position) const;
    std::optional<Point> nearestExit(DropletId droplet, const Occupancy& occupied) const;
    void refreshEvacuations(const Occupancy& occupied);
    void discardUnusedFields(Point target);
    void environmentChanged();
    std::vector<int> components(const std::vector<unsigned char>& blocked) const;
    const std::vector<int>& openComponents();
    const std::vector<int>& futureComponents(const VirtualModule& module);
    std::optional<Point> nextCrossingMove(DropletId droplet, int module_id,
                                           const Occupancy& occupied);
    std::optional<Point> nextDetourMove(DropletId droplet, Point target,
                                         int allowed_region, const Occupancy& occupied);
    std::vector<Point> soloPath(DropletId id, Point target, int allowed_region,
                                const Occupancy& occupied) const;
    bool recoverPair(Occupancy& occupied, RouteDecisionTrace* trace);
    PibtGate pibtGate() const;
    bool protocolPibt() const;
    int reservedFor(DropletId id) const;
    void planPibt(const Occupancy& occupied, RouteDecisionTrace* trace);
    void planCrossStep(Occupancy& occupied, RouteClock::time_point deadline);
    bool matchesCrossSnapshot(const CrossSnapshot& snapshot) const;
    void startCrossSearch(const Occupancy& occupied);
    void advanceCrossSearch(RouteClock::time_point deadline);
    bool replayCrossStep(Occupancy& occupied);
    void holdCrossParticipants(Occupancy& occupied);
    void applyCrossFeedback(const DropletPositions& observed);
    DropletId forwardBlocker(DropletId droplet, const Occupancy& occupied);
    std::optional<DropletPair> mutuallyBlockedPair(const Occupancy& occupied);
    PairState pairState(DropletPair droplets) const;
    bool searchPair(DropletPair droplets, const PairState& start, Occupancy& occupied,
                    std::size_t search_limit, RouteDecisionTrace* trace);
    DropletId parkedBlocker(Point candidate, const Occupancy& fixed) const;
    bool planParkedYield(Occupancy& occupied);
    bool searchParkedYield(const Occupancy& occupied);
    bool replayParkedYield(Occupancy& occupied);
    void applyParkedYieldFeedback(const DropletPositions& observed);
    bool replayPairStep(Occupancy& occupied, RouteDecisionTrace* trace);
    void clearPairPlan();
    void applyPairFeedback(const DropletPositions& observed);
    std::map<int, DropletId> terminalLeaders() const;
    void installUpdatedField(CostFieldKey key, std::vector<int> field);
    int futureCost(Point candidate, DropletId droplet,
                   int allowed_region, const Occupancy& occupancy,
                   const std::vector<int>& field) const;
    const std::vector<int>& fieldFor(Point target, int allowed_module);
    void refreshUnusableField(CostFieldKey key, const std::array<Point, 4>& candidates,
                              DropletId droplet, int allowed_region,
                              const Occupancy& occupied);
};

}  // namespace dmf
