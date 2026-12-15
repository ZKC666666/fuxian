#include "dmf/batch_plan.hpp"
#include "dmf/experiment_metrics.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace dmf;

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

constexpr std::array<Configuration, 6> configurations{{
    {30, 2, 1, 4}, {30, 2, 2, 3}, {30, 3, 1, 3},
    {60, 3, 1, 5}, {60, 4, 2, 6}, {60, 5, 2, 7}
}};
constexpr std::array<int, 4> pass_rates{100, 90, 80, 70};
constexpr std::array<const char*, 4> paths{"Short", "Medium-1", "Medium-2", "Long"};
constexpr int seeds = 5;
constexpr int max_steps = 1000;

struct TableIiiCase {
    Configuration config{30, 0, 0, 0};
    int detect_cycles = 0;
    int mix_cycles = 0;
    Point waste{};
    std::map<std::string, Point> ports;
    std::string outcomes;
};

std::string siteName(const char* operation, int site) {
    return std::string(operation) + '_' + std::to_string(site);
}

TableIiiCase readTableIiiCase(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read Table III variable-length input");
    const auto number = [&](std::string_view label) {
        std::string field;
        int value = 0;
        if (!(input >> field >> value) || field != label) {
            throw std::invalid_argument("expected field " + std::string(label));
        }
        return value;
    };
    TableIiiCase test;
    test.config.chip_side = number("board");
    test.config.samples = number("samples");
    test.config.controls = number("controls");
    test.config.conditions = number("conditions");
    const auto& config = test.config;
    const bool supported = (config.samples == 2 && config.controls == 1 && config.conditions == 1) ||
        (config.samples == 3 && config.controls == 1 && config.conditions == 1) ||
        (config.samples == 1 && config.controls == 1 && config.conditions == 2);
    if (config.chip_side != 30 || !supported) throw std::invalid_argument("unsupported Table III configuration");
    test.detect_cycles = number("detect_cycles");
    test.mix_cycles = number("mix_cycles");
    if (test.detect_cycles < 1 || test.detect_cycles > 200 || test.mix_cycles != 5) {
        throw std::invalid_argument("expected Detect between 1 and 200 and Mix of 5 steps");
    }
    std::map<std::pair<int, int>, bool> used;
    const auto port = [&](const std::string& label, bool shared_reagent = false) {
        std::string field;
        Point point{};
        const int edge = config.chip_side - 1;
        if (!(input >> field >> point.x >> point.y) || field != label ||
            point.x < 0 || point.y < 0 || point.x > edge || point.y > edge ||
            (point.x != 0 && point.y != 0 && point.x != edge && point.y != edge)) {
            throw std::invalid_argument("invalid board port " + label);
        }
        for (const auto& [position, old_shared] : used) {
            const auto [x, y] = position;
            const auto distance = std::max(std::abs(x - point.x), std::abs(y - point.y));
            if (distance < 2 && !(distance == 0 && shared_reagent && old_shared)) {
                throw std::invalid_argument("ports violate minimum separation");
            }
        }
        used.emplace(std::make_pair(point.x, point.y), shared_reagent);
        return point;
    };
    test.waste = port("waste");
    for (int site = 0; site < config.sites(); ++site) {
        for (const char* operation : {"dispense_a", "dispense_b"}) {
            const auto label = siteName(operation, site);
            test.ports.emplace(label, port(label, config.conditions > 1 && std::string_view(operation) == "dispense_b"));
        }
    }
    std::string field;
    if (!(input >> field >> test.outcomes) || field != "outcomes" ||
        test.outcomes.size() != static_cast<std::size_t>(config.sites()) ||
        test.outcomes.find_first_not_of("PF") != std::string::npos || input >> field) {
        throw std::invalid_argument("expected one P/F first-check outcome per site and no trailing fields");
    }
    return test;
}

void addPreparation(BlockSpec& block, int site) {
    const auto a = siteName("dispense_a", site);
    const auto b = siteName("dispense_b", site);
    block.operations.push_back({a, OperationType::Dispense, {}, 1});
    block.operations.push_back({b, OperationType::Dispense, {}, 1});
    block.operations.push_back({siteName("check", site), OperationType::Detect,
                                {InputRef::output(a), InputRef::output(b)}, 2});
}

Protocol makeProtocol(int site_count) {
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

std::map<std::string, Point> inletPositions(const Configuration& config) {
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

std::string firstCheckOutcomes(const Configuration& config, int pass_rate, unsigned seed) {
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

bool complete(const DynamicDag& dag, BlockInstanceId block, const std::string& id) {
    return dag.operation(dag.operationFor(block, id)).state == OperationState::Completed;
}

void advanceSites(DynamicDag& dag, std::vector<Site>& sites, std::string_view outcomes,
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

void writeTrialFrame(std::ostream& trace, const StepReport& report, const DynamicDag& dag,
                     const DropletPositions& positions) {
    trace << "step=" << report.step << " positions:";
    for (const auto& [key, point] : positions) trace << " d" << key << "@(" << point.x << ',' << point.y << ')';
    const auto writeEvents = [&](const char* label, const std::vector<OperationInstanceId>& ids) {
        trace << " | " << label << ':';
        for (const auto id : ids) {
            const auto& op = dag.operation(id);
            trace << ' ' << dag.blockName(op.block_instance) << '/' << op.spec_id;
        }
    };
    writeEvents("started", report.started);
    writeEvents("completed", report.completed);
    trace << '\n';
}

Result runTrial(const Configuration& config, const std::string& outcomes, bool batch,
                const TableIiiCase* test = nullptr, std::ostream* trace = nullptr) {
    const int site_count = config.sites();
    const int edge = config.chip_side - 1;
    DynamicDag dag(makeProtocol(site_count));
    const auto start_block = dag.activateStart({});
    std::vector<Site> sites(site_count, Site{start_block, SiteStage::Checking, 1, {}});
    DropletPositions positions;
    VirtualChip chip(config.modulesPerSide(), config.modulesPerSide(), 3,
                     config.chip_side, config.chip_side);
    UpperLayer upper(dag, std::move(chip),
        {{OperationType::Dispense, {1, 1, 1}}, {OperationType::Detect, {3, 3, test ? test->detect_cycles : 8}},
         {OperationType::Mix, {3, 3, test ? test->mix_cycles : 29}}},
        positions, {{OperationType::Waste, test ? test->waste : Point{0, edge}}},
        test ? test->ports : inletPositions(config));
    Router router(config.chip_side, config.chip_side, positions, upper.minimumSeparation(),
                  test ? CostFieldMode::WaitForLatest : CostFieldMode::Asynchronous);
    DropletId next_droplet = 1;
    ExecutionLoop loop(dag, upper, router, [&](OperationInstanceId operation) {
        switch (dag.operationType(operation)) {
            case OperationType::Dispense:
            case OperationType::Mix: return CompletionFeedback{{next_droplet++}, std::nullopt};
            case OperationType::Detect: return CompletionFeedback{{next_droplet++, next_droplet++}, std::nullopt};
            default: return CompletionFeedback{{}, std::nullopt};
        }
    });
    ExperimentMetrics metrics(config.chip_side, config.chip_side, router.minimumSeparation());

    BatchPlan plan;
    DropletPositions execution_positions;
    bool merge_activated = false;
    Result result;
    if (test) result.timing.resize(site_count);
    using Clock = std::chrono::steady_clock;
    try {
        while (result.steps < max_steps) {
            const auto started = Clock::now();
            const auto report = loop.step();
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                Clock::now() - started).count();
            result.steps = report.step;
            result.loop_ms += static_cast<double>(elapsed) / 1000.0;
            metrics.observe(report, positions, elapsed);
            if (trace) writeTrialFrame(*trace, report, dag, positions);
            const auto started_mixes = std::count_if(report.started.begin(), report.started.end(),
                [&](const auto op) { return dag.operationType(op) == OperationType::Mix; });
            if (started_mixes != 0) {
                if (started_mixes != site_count || result.mix_start_step != 0 ||
                    result.last_accept_step >= result.steps) {
                    throw std::logic_error("final Mix operations did not start together after all checks");
                }
                result.mix_start_step = result.steps;
            }
            for (const auto op : report.completed) {
                if (dag.operationType(op) == OperationType::Mix) ++result.mixed;
                if (!test) continue;
                const auto& name = dag.operation(op).spec_id;
                const auto& block = dag.blockName(dag.operation(op).block_instance);
                for (int site = 0; site < site_count; ++site) {
                    auto& timing = result.timing[site];
                    if (block == "merge" && name == siteName("mix", site)) timing.mix_done = result.steps;
                    if (block != siteName("retry", site)) continue;
                    if (name == siteName("dispense_a", site)) timing.retry_a = result.steps;
                    if (name == siteName("dispense_b", site)) timing.retry_b = result.steps;
                }
            }

            if (batch) {
                plan.push_back(captureBatchStep(report, dag, positions));
                if (!dag.activatedOperationsComplete()) continue;
                replayBatch(plan, execution_positions);
                if (execution_positions != positions) {
                    throw std::logic_error("batch replay end positions diverged from its plan");
                }
                plan.clear();
                ++result.batch_plans;
            }
            if (merge_activated) {
                if (loop.allDone()) break;
                continue;
            }
            advanceSites(dag, sites, outcomes, result);
            if (!std::all_of(sites.begin(), sites.end(), [](const Site& site) {
                    return site.stage == SiteStage::Accepted;
                })) continue;
            std::vector<DropletId> inputs;
            for (const auto& site : sites) inputs.insert(inputs.end(), site.accepted.begin(), site.accepted.end());
            dag.activateReadyBlock("merge", std::move(inputs));
            merge_activated = true;
        }
        if (merge_activated && loop.allDone()) {
            const int failures = static_cast<int>(std::count(outcomes.begin(), outcomes.end(), 'F'));
            const auto counts = metrics.summary();
            const int expected_routes = 4 * (site_count + failures);
            const int expected_batches = batch ? (failures == 0 ? 2 : 4) : 0;
            if (result.checks != site_count + failures || result.retries != failures ||
                result.discarded != 2 * failures || result.mix_start_step == 0 ||
                result.mixed != site_count || result.batch_plans != expected_batches ||
                positions.size() != static_cast<std::size_t>(site_count) ||
                counts.route_requests != expected_routes || counts.route_arrivals != expected_routes) {
                throw std::logic_error("completed trial has inconsistent operation or route counts");
            }
            result.status = "complete";
        } else {
            result.error = "step limit reached";
        }
    } catch (const std::exception& error) {
        result.status = "failed";
        result.error = error.what();
    }
    return result;
}

int runTableIiiCase(const char* input_path, const char* trace_path) {
    const auto test = readTableIiiCase(input_path);
    std::error_code path_error;
    if (std::filesystem::equivalent(input_path, trace_path, path_error)) {
        throw std::invalid_argument("input and trace must be different files");
    }
    std::ofstream trace(trace_path);
    if (!trace) throw std::runtime_error("cannot create Table III trace");
    const auto result = runTrial(test.config, test.outcomes, false, &test, &trace);
    for (std::size_t index = 0; index < result.timing.size(); ++index) {
        const auto& timing = result.timing[index];
        trace << "site=" << index + 1 << " first_check=" << timing.first_check << " waste_done=" << timing.waste_done
              << " retry_a=" << timing.retry_a << " retry_b=" << timing.retry_b << " accepted=" << timing.accepted
              << " mix_done=" << timing.mix_done << " discarded=" << timing.discarded << '\n';
    }
    trace << "result=" << result.status << " steps=" << result.steps << " last_accept=" << result.last_accept_step
          << " mix_start=" << result.mix_start_step << " mixed=" << result.mixed << '\n';
    trace.close();
    if (!trace) throw std::runtime_error("cannot write Table III trace");
    if (result.status != "complete") {
        std::cerr << (result.status == "timeout" ? "step_limit" : "runtime_error")
                  << " after_step=" << result.steps << ": " << result.error << '\n';
        return 1;
    }
    std::cout << "Table III C++ variable-length complete, steps=" << result.steps << '\n';
    return 0;
}

std::string csvQuote(std::string_view input) {
    std::string quoted = "\"";
    for (const auto c : input) {
        if (c == '"') quoted += '"';
        quoted += c;
    }
    return quoted + '"';
}

int runExperiments(bool pilot, const std::string& filename) {
    std::ofstream out(filename);
    if (!out) throw std::runtime_error("cannot write " + filename);
    out << "config,chip_side,sites,path,first_pass_percent,seed,outcomes,mode,status,steps,"
           "checks,retries,discarded,last_accept_step,mix_start_step,mixed,batch_plans,"
           "avg_cpp_step_ms,error\n" << std::fixed << std::setprecision(6);
    int complete_trials = 0;
    int total_trials = 0;
    const auto config_count = pilot ? 1u : configurations.size();
    for (std::size_t i = 0; i < config_count; ++i) {
        const auto& config = configurations[i];
        for (std::size_t scenario = 0; scenario < paths.size(); ++scenario) {
            if (pilot && scenario != 0 && scenario + 1 != paths.size()) continue;
            for (unsigned seed = 6201; seed < 6201 + seeds; ++seed) {
                const auto outcomes = firstCheckOutcomes(config, pass_rates[scenario], seed);
                for (const bool batch : {false, true}) {
                    const auto run = runTrial(config, outcomes, batch);
                    ++total_trials;
                    if (run.status == "complete") ++complete_trials;
                    out << config.name() << ',' << config.chip_side << ',' << config.sites() << ','
                        << paths[scenario] << ',' << pass_rates[scenario] << ',' << seed << ','
                        << outcomes << ',' << (batch ? "batch_plan" : "immediate") << ','
                        << run.status << ',' << run.steps << ',' << run.checks << ',' << run.retries
                        << ',' << run.discarded << ',' << run.last_accept_step << ',' << run.mix_start_step
                        << ',' << run.mixed << ',' << run.batch_plans << ','
                        << run.loop_ms / std::max(run.steps, 1) << ',' << csvQuote(run.error) << '\n';
                }
            }
        }
    }
    out.close();
    if (!out) throw std::runtime_error("could not save " + filename);
    std::cout << "Table II " << (pilot ? "pilot" : "full run") << ": " << complete_trials << '/'
              << total_trials << " complete; " << filename << '\n';
    return complete_trials == total_trials ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "--pilot";
    if (mode == "--table-iii") {
        if (argc != 4) {
            std::cerr << "usage: dmf_paper_table_ii --table-iii INPUT TRACE\n";
            return 2;
        }
        try {
            return runTableIiiCase(argv[2], argv[3]);
        } catch (const std::exception& error) {
            std::cerr << "Table III: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc > 3 || (mode != "--pilot" && mode != "--all")) {
        std::cerr << "usage: dmf_paper_table_ii [--pilot|--all] [results.csv]\n";
        return 2;
    }
    try {
        const bool pilot = mode == "--pilot";
        return runExperiments(pilot, argc == 3 ? argv[2] :
                              pilot ? "paper_table_ii_pilot.csv" : "paper_table_ii_trials.csv");
    } catch (const std::exception& error) {
        std::cerr << "Table II: " << error.what() << '\n';
        return 2;
    }
}
