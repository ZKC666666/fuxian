#pragma once
#include "dmf/execution_loop.hpp"
#include <algorithm>
#include <numeric>
#include <random>
#include <string_view>

namespace dmf::review_flow {
struct Configuration {
    int chip_side;
    int samples;
    int controls;
    int conditions;

    int sites() const { return (samples + controls) * conditions; }
    int modulesPerSide() const { return chip_side == 30 ? 4 : 9; }
    std::string name() const {
        return "N" + std::to_string(samples) + "_C" + std::to_string(controls) +
               "_M" + std::to_string(conditions);
    }
};

inline std::string siteName(const char* operation, int site) {
    return std::string(operation) + '_' + std::to_string(site);
}

inline void addPreparation(BlockSpec& block, int site) {
    const auto a = siteName("dispense_a", site);
    const auto b = siteName("dispense_b", site);
    block.operations.push_back({a, OperationType::Dispense, {}, 1});
    block.operations.push_back({b, OperationType::Dispense, {}, 1});
    block.operations.push_back({siteName("check", site), OperationType::Detect,
                                {InputRef::output(a), InputRef::output(b)}, 2});
}

inline Protocol makeProtocol(int site_count) {
    BlockSpec start{"start", 0, {}, {}};
    BlockSpec merge{"merge", static_cast<std::size_t>(2 * site_count), {}, {}};
    BlockSpec discard{"discard", 2, {{"waste_a", OperationType::Waste, {InputRef::entry(0)}, 0},
                                     {"waste_b", OperationType::Waste, {InputRef::entry(1)}, 0}}, {}};
    Protocol protocol{"start", {{discard.id, discard}}};
    for (int site = 0; site < site_count; ++site) {
        addPreparation(start, site);
        BlockSpec retry{siteName("retry", site), 0, {}, {}};
        addPreparation(retry, site);
        const auto id = retry.id;
        protocol.blocks.emplace(id, std::move(retry));
        const auto a = static_cast<std::size_t>(2 * site);
        merge.operations.push_back({siteName("mix", site), OperationType::Mix,
                                    {InputRef::entry(a), InputRef::entry(a + 1)}, 1});
    }
    protocol.blocks.emplace("start", std::move(start));
    protocol.blocks.emplace("merge", std::move(merge));
    return protocol;
}

inline std::map<std::string, Point> inletPositions(const Configuration& config) {
    std::map<std::string, Point> ports;
    const int edge = config.chip_side - 1;
    const int pair_slots = (edge - 5) / 4 + 1;
    for (int site = 0; site < config.sites(); ++site) {
        const int side = site % 4;
        const int on_side = (config.sites() + 3 - side) / 4;
        const int slot = (2 * (site / 4) + 1) * pair_slots / (2 * on_side);
        const int first = 3 + 4 * slot;
        const auto point = [side, edge](int along) {
            switch (side) {
                case 0: return Point{0, along};
                case 1: return Point{edge, along};
                case 2: return Point{along, 0};
                default: return Point{along, edge};
            }
        };
        ports.emplace(siteName("dispense_a", site), point(first));
        ports.emplace(siteName("dispense_b", site), point(first + 2));
    }
    return ports;
}

inline std::string firstCheckOutcomes(const Configuration& config, int pass_rate, unsigned seed) {
    const int count = config.sites();
    const int rejected = (count * (100 - pass_rate) + 50) / 100;
    std::vector<int> order(count);
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 engine(seed);
    std::shuffle(order.begin(), order.end(), engine);
    std::string outcomes(count, 'P');
    for (int i = 0; i < rejected; ++i) outcomes.at(order[i]) = 'F';
    return outcomes;
}

enum class SiteStage { Checking, Discarding, Accepted };

struct Site {
    BlockInstanceId block;
    SiteStage stage = SiteStage::Checking;
    int attempt = 1;
    std::vector<DropletId> accepted;
};

struct SiteTiming {
    int first_check = 0;
    int waste_done = 0;
    int retry_a = 0;
    int retry_b = 0;
    int accepted = 0;
    int mix_done = 0;
    int discarded = 0;
};

struct Result {
    int steps = 0;
    int checks = 0;
    int retries = 0;
    int discarded = 0;
    int last_accept_step = 0;
    int mix_start_step = 0;
    int mixed = 0;
    int batch_plans = 0;
    double loop_ms = 0;
    std::string status = "timeout";
    std::string error;
    std::vector<SiteTiming> timing;
};

inline bool complete(const DynamicDag& dag, BlockInstanceId block, const std::string& id) {
    return dag.operation(dag.operationFor(block, id)).state == OperationState::Completed;
}

inline void advanceSites(DynamicDag& dag, std::vector<Site>& sites, std::string_view outcomes,
                  Result& result) {
    for (std::size_t index = 0; index < sites.size(); ++index) {
        auto& site = sites[index];
        if (site.stage == SiteStage::Checking) {
            const auto& check = dag.operation(dag.operationFor(site.block, siteName("check", static_cast<int>(index))));
            if (check.state != OperationState::Completed) continue;
            ++result.checks;
            if (!result.timing.empty() && site.attempt == 1) result.timing[index].first_check = result.steps;
            if (site.attempt == 1 && outcomes[index] == 'F') {
                site.block = dag.activateReadyBlock("discard", check.outputs);
                site.stage = SiteStage::Discarding;
            } else {
                site.accepted = check.outputs;
                site.stage = SiteStage::Accepted;
                result.last_accept_step = result.steps;
                if (!result.timing.empty()) result.timing[index].accepted = result.steps;
            }
        } else if (site.stage == SiteStage::Discarding &&
                   complete(dag, site.block, "waste_a") && complete(dag, site.block, "waste_b")) {
            result.discarded += 2;
            ++result.retries;
            if (!result.timing.empty()) {
                result.timing[index].waste_done = result.steps;
                result.timing[index].discarded = 2;
            }
            site.block = dag.activateReadyBlock(siteName("retry", static_cast<int>(index)), {});
            site.stage = SiteStage::Checking;
            ++site.attempt;
        }
    }
}
}  // namespace dmf::review_flow
