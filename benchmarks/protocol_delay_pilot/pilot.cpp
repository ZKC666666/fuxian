#include "dmf/experiment_metrics.hpp"
#include "paper_parallel_case.hpp"
#include "retry_choice.hpp"
#include "case46.hpp"
#include "owner_probe.hpp"
#include "joint_search.hpp"
#include "protocol_audit.hpp"
#include "survey_input.hpp"
#include "review_flow.hpp"
#include "impact_trace.hpp"
#include "priority_score.hpp"
#include "conflict_order.hpp"
#include "task_priority.hpp"
#include "site_probe.hpp"
#include "preview_score.hpp"
#include "window_policy.hpp"
#include "cycle_recovery.hpp"
#include "detour_choices.hpp"
#include "detour_prediction.hpp"
#include "progress_detector.hpp"
#include "swap_policy.hpp"
#include "wave_profile.hpp"
#include "wait_probe.hpp"
#include "blockage_probe.hpp"
#include "dependency_snapshot.hpp"
#include "decision_probe.hpp"
#include <memory>
#include <iomanip>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace dmf;
struct Site { int step; MoveCommand move; };
struct Pulse {
    std::vector<MoveCommand> moves;
    DropletPositions positions;
    std::vector<int> starts, completions;
};
struct Run {
    struct Tick {
        int step;
        long long ns;
        bool searched;
        delay_pilot::Counters stats;
        Point a, b, old_a, old_b, next_a, next_b;
    };
    std::vector<Tick> recovery;
    delay_pilot::Timing routing, search;
    int first_search = -1, failed_searches = 0, limit_hits = 0;
    std::vector<Pulse> pulses;
    std::map<int, std::vector<Site>> travel;
    std::map<int, int> arrival, start;
    std::map<int, std::string> destination;
    int finish = -1;
    int injected = 0;
    bool repeated = false;
    bool retry_accepted = false;
    std::optional<Point> next_destination;
    int last_protocol_event = 0;
    std::string unfinished_routes;
};

bool sameMove(const MoveCommand& a, const MoveCommand& b) {
    return a.droplet == b.droplet && a.from == b.from && a.to == b.to;
}
void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
// Recheck both commanded and observed pulses, including stationary droplets.
void auditMoves(const DropletPositions& before, const DropletPositions& previous,
                const StepReport& report, int side) {
    for (bool use_feedback : {false, true}) {
        auto endpoints = before;
        require(report.moves.size() == report.observed.size(), "feedback count");
        for (size_t i = 0; i < report.moves.size(); ++i) {
            const auto& m = report.moves[i];
            const auto& observation = report.observed[i];
            auto p = use_feedback ? observation.observed : m.to;
            require(observation.droplet == m.droplet && before.at(m.droplet) == m.from,
                    "command origin or observation id");
            require((observation.observed == m.to || observation.observed == m.from) &&
                    std::abs(p.x-m.from.x) + std::abs(p.y-m.from.y) <= 1 &&
                    p.x >= 0 && p.x < side && p.y >= 0 && p.y < side, "illegal move");
            endpoints.at(m.droplet) = p;
        }
        for (const auto& [id, p] : endpoints) {
            for (const auto& [other, q] : before) {
                if (id == other) continue;
                const auto old = previous.find(other);
                for (auto cell : {q, endpoints.at(other), old == previous.end() ? q : old->second}) {
                    require(std::max(std::abs(p.x-cell.x), std::abs(p.y-cell.y)) >= 2,
                            "pulse spacing violation");
                }
            }
        }
    }
}

Run simulate(const paper::ParallelCase& cfg, const std::vector<std::string>& branches,
             const Run* reference = nullptr, const Site* fault = nullptr, bool retry_once = false,
             int limit = 500, delay_pilot::Case46* diagnosis = nullptr,
             delay_pilot::WitnessReplay* replay = nullptr, delay_pilot::ProtocolAudit* audit = nullptr,
             const delay_pilot::SurveyInput* survey = nullptr) {
    DynamicDag dag(paper::makeProtocol(cfg));
    dag.activateStart({});
    DropletPositions positions, previous;
    VirtualChip chip(cfg.modules_per_side, cfg.modules_per_side, 3, cfg.chip_side, cfg.chip_side);
    UpperLayer upper(dag, chip, {{OperationType::Dispense,{1,1,1}}, {OperationType::Mix,{3,3,3}},
                    {OperationType::Detect,{3,3,2}}}, positions,
                    {{OperationType::Output,cfg.outputPort()}, {OperationType::Waste,cfg.wastePort()}},
                    survey ? survey->ports : paper::sourcePorts(cfg));
    Router router(cfg.chip_side, cfg.chip_side, positions, 2, CostFieldMode::WaitForLatest,
                  1, PairRecoveryMode::OnRepetition, survey ? RoutingMode::ProtocolPibt :
                  audit ? audit->mode : RoutingMode::CostField);
    const auto outcomes = paper::feedbackFor(branches);
    Run run;
    delay_pilot::limitHits = 0;
    ExecutionLoop loop(dag, upper, router, [&](int op) {
        auto it = outcomes.find(dag.operation(op).spec_id);
        return it == outcomes.end() ? CompletionFeedback{} : it->second;
    }, [&](const MoveCommand& m, int step) {
        if (fault && step == fault->step && sameMove(m, fault->move)) {
            ++run.injected;
            return m.from;
        }
        return m.to;
    });
    ExperimentMetrics metrics(cfg.chip_side, cfg.chip_side, 2);
    std::map<int, int> active;
    int completed = 0;
    for (int step = 1; step <= limit && !loop.allDone(); ++step) {
        if (survey && survey->switchAfter > 0 && step == survey->switchAfter + 1)
            StallObserver::activate(router, survey->recovery, survey->order);
        const auto before = positions;
        delay_pilot::retry.reset();
        delay_pilot::accepted = false;
        if (retry_once && step == fault->step + 1) delay_pilot::retry = fault->move;
        if (replay && step>128 && step<=135) delay_pilot::witness = &replay->pulses.at(step);
        const auto searches = router.pairSearches();
        const auto detours = router.detourSearches();
        delay_pilot::routingNs = -1;
        delay_pilot::costPrefix = audit && step <= audit->prefixEnd;
        RouteDecisionTrace watched{3};
        const bool sample = audit && audit->diagnostic && step == 129;
        StallObserver::current = survey ? survey->monitor : nullptr;
        auto report = loop.step(diagnosis ? &diagnosis->decision : sample ? &watched : nullptr);
        StallObserver::current = nullptr;
        delay_pilot::costPrefix = false;
        if (sample && before.count(3) && before.count(4)) {
            auto& output = *audit->diagnostic;
            for (const auto& c : watched.candidates)
                output << audit->prefix << ',' << step << ',' << before.size() << ','
                       << delay_pilot::xy(before.at(3)) << ',' << delay_pilot::xy(before.at(4)) << ','
                       << delay_pilot::xy(previous.at(3)) << ',' << delay_pilot::xy(previous.at(4)) << ','
                       << report.active_blockages << ',' << upper.upcomingBlockages().size() << ','
                       << delay_pilot::xy(watched.target) << ',' << delay_pilot::xy(watched.chosen)
                       << ',' << delay_pilot::xy(c.point) << ',' << c.rejection << ',' << c.cost << '\n';
        }
        if (delay_pilot::routingNs >= 0) run.routing.record(delay_pilot::routingNs);
        if (survey && survey->decisions && delay_pilot::routingNs >= 0) {
            const auto [leader, waiter] = StallObserver::orderedPair(router);
            survey->decisions->push_back({step, delay_pilot::routingNs, leader, waiter,
                router.detourSearches()-detours, router.crossStepLast().expansions});
        }
        if (router.pairSearches() > searches) {
            if (run.first_search < 0) run.first_search = step;
            run.search.record(delay_pilot::routingNs);
        }
        delay_pilot::witness = nullptr;
        if (delay_pilot::probe && !run.start.count(3) && before.count(3) && before.count(4) &&
            (router.pairSearches() > searches || delay_pilot::probe->stats.length)) {
            auto endpoint = [&](int id) {
                for (const auto& m : report.observed) if (m.droplet == id) return m.observed;
                return before.at(id);
            };
            run.recovery.push_back({step, delay_pilot::routingNs, router.pairSearches() > searches,
                delay_pilot::probe->stats, before.at(3), before.at(4), previous.at(3), previous.at(4),
                endpoint(3), endpoint(4)});
        }
        if (replay) replay->record(report,positions,dag);
        if (diagnosis) diagnosis->record(report, before, previous, positions, upper, router);
        if (delay_pilot::accepted) run.retry_accepted = true;
        delay_pilot::retry.reset();
        auditMoves(before, previous, report, cfg.chip_side);
        if (audit) audit->observe(report, router);
        previous = before;
        metrics.observe(report, positions, 0);
        Pulse pulse{report.moves, positions, report.started, report.completed};
        if (fault && step <= fault->step) {
            const auto& base = reference->pulses.at(step-1);
            require(std::equal(pulse.moves.begin(), pulse.moves.end(), base.moves.begin(),
                               base.moves.end(), sameMove), "mismatched commands before injection");
            if (step < fault->step)
                require(pulse.positions == base.positions && pulse.starts == base.starts &&
                        pulse.completions == base.completions, "mismatched prefix");
        }
        if (!fault || survey) run.pulses.push_back(std::move(pulse));
        for (const auto& task : report.routing_tasks) {
            require(active.emplace(task.droplet, task.operation).second, "duplicate route");
            run.destination[task.droplet] = dag.operation(task.operation).spec_id;
            if (run.destination[task.droplet] == "finish")
                run.destination[task.droplet] = dag.blockName(dag.operation(task.operation).block_instance);
        }
        for (const auto& m : report.moves) {
            if (!fault && active.count(m.droplet) && !(m.from == m.to))
                run.travel[m.droplet].push_back({step, m});
            if (fault && step == fault->step+1 && m.droplet == fault->move.droplet) {
                run.next_destination = m.to;
                run.repeated = sameMove(m,fault->move);
            }
        }
        for (const auto& a : report.route_arrivals) {
            require(active.at(a.droplet) == a.operation, "arrival task mismatch");
            active.erase(a.droplet);
            require(run.arrival.emplace(a.droplet, step).second, "duplicate arrival");
        }
        for (int op : report.started)
            for (int id : dag.operation(op).inputs)
                require(run.start.emplace(id, step).second, "duplicate consuming operation");
        completed += static_cast<int>(report.completed.size());
        if (!report.route_arrivals.empty() || !report.started.empty() || !report.completed.empty())
            run.last_protocol_event = step;
        if (loop.allDone()) {
            require(positions.empty() && active.empty() && completed == 5*cfg.groups &&
                    metrics.summary().route_requests == 4*cfg.groups &&
                    metrics.summary().route_arrivals == 4*cfg.groups, "incomplete end state");
            for (int g=0; g<cfg.groups; ++g)
                require(run.destination.at(3*cfg.groups+g+1) == branches[g], "branch mismatch");
            run.finish = step;
        }
    }
    for (const auto& [id, op] : active) {
        const auto p = positions.at(id);
        run.unfinished_routes += std::to_string(id) + ":" + run.destination.at(id) + "@"
                               + std::to_string(p.x) + "/" + std::to_string(p.y) + " ";
    }
    require(run.injected == (fault ? 1 : 0), "wrong number of injected failures");
    run.failed_searches = router.pairRecoveryFailures();
    run.limit_hits = delay_pilot::limitHits;
    return run;
}
int value(const std::map<int,int>& times, int id) {
    auto found = times.find(id);
    return found == times.end() ? -1 : found->second;
}
void emit(std::ostream& out, const Run& run, int id) {
    out << ',' << value(run.arrival,id) << ',' << value(run.start,id) << ',' << run.finish;
}
void workload(std::ostream& out, int groups, int pct, unsigned seed) {
    const auto cfg = paper::caseForGroups(groups).value();
    const auto branches = paper::outcomesFor(cfg, pct, seed);
    std::string pattern;
    for (const auto& branch : branches) pattern += branch == "output" ? 'O' : 'W';
    auto base = simulate(cfg, branches);
    require(base.finish > 0, "reference timed out");
    int sites = 0;
    for (const auto& [id, moves] : base.travel) {
        for (size_t i = 0; i < moves.size(); ++i) {
            const auto& site = moves[i];
            const auto retry = simulate(cfg, branches, &base, &site, true);
            const auto replan = simulate(cfg, branches, &base, &site, false);
            out << groups << ',' << pct << ',' << seed << ',' << pattern << ',' << id << ','
                << base.destination.at(id) << ',' << (moves.size()==1 ? "only" :
                    i==0 ? "first" : i+1==moves.size() ? "last" : "middle")
                << ',' << site.step << ',' << site.move.from.x << ',' << site.move.from.y
                << ',' << site.move.to.x << ',' << site.move.to.y;
            emit(out, base, id); emit(out, retry, id); emit(out, replan, id);
            out << ',' << retry.repeated << ',' << replan.repeated << ',' << retry.retry_accepted << '\n';
            ++sites;
        }
    }
    out.flush();
    require(out.good(), "cannot write results");
    std::cout << groups << " groups, " << pct << "%, baseline " << base.finish
              << " steps, " << sites << " paired sites" << std::endl;
}
void inspect(std::ostream& out, int groups, int pct, unsigned seed, int id, int step) {
    const auto cfg = paper::caseForGroups(groups).value();
    const auto branches = paper::outcomesFor(cfg, pct, seed);
    const auto base = simulate(cfg, branches);
    const auto& moves = base.travel.at(id);
    const auto it = std::find_if(moves.begin(), moves.end(), [step](const Site& s){ return s.step == step; });
    require(it != moves.end(), "inspection site not found");
    for (bool retry : {false, true}) {
        const auto run = simulate(cfg, branches, &base, &*it, retry, 2000);
        out << groups << ',' << pct << ',' << seed << ',' << id << ',' << step
            << ',' << (retry ? "retry" : "replan") << ',' << it->move.to.x << ',' << it->move.to.y;
        if (run.next_destination) out << ',' << run.next_destination->x << ',' << run.next_destination->y;
        else out << ",,";
        emit(out, base, id); emit(out, run, id);
        out << ',' << run.last_protocol_event << ',' << run.unfinished_routes << '\n';
    }
}
void probeOwners(std::ostream& out, int groups, int pct, int seed, bool focus) {
    const auto cfg = paper::caseForGroups(groups).value();
    const auto branches = paper::outcomesFor(cfg, pct, seed);
    delay_pilot::allowOwners = false;
    const auto base = simulate(cfg, branches);
    require(base.finish > 0, "reference timed out");
    int sites = 0;
    for (const auto& [id, moves] : base.travel) {
        for (const auto& site : moves) {
            if (focus && !(id == 3 && site.step == 9) && !(id == 46 && site.step == 8)) continue;
            ++sites;
            for (bool retry : {false, true}) {
                for (int pass : {0, 1}) {
                    delay_pilot::allowOwners = (sites + pass + int(retry)) % 2 != 0;
                    const auto r = simulate(cfg, branches, &base, &site, retry, focus ? 2000 : 500);
                    out << groups << ',' << pct << ',' << seed << ',' << id << ',' << site.step
                        << ',' << site.move.from.x << ',' << site.move.from.y
                        << ',' << site.move.to.x << ',' << site.move.to.y
                        << ',' << (retry ? "retry" : "replan") << ',' << delay_pilot::allowOwners
                        << ',' << base.finish << ',' << r.finish << ',' << r.last_protocol_event
                        << ',' << r.first_search << ',' << r.failed_searches << ',' << r.limit_hits
                        << ',' << value(r.arrival,3) << ',' << value(r.arrival,4)
                        << ',' << value(r.start,3) << ',' << r.unfinished_routes;
                    for (const auto& t : {r.routing, r.search})
                        out << ',' << t.decisions << ',' << t.total << ',' << t.peak << ',' << t.over;
                    out << '\n';
                }
            }
        }
    }
    out.flush();
    require(out.good() && (!focus || sites == 2), "owner probe incomplete");
    std::cout << groups << " groups, " << pct << "%, " << sites << " sites" << std::endl;
}
#include "search_trials.inc"
#include "protocol_trials.inc"
#include "survey.inc"
#include "ordered_trials.inc"
#include "impact_trials.inc"
#include "priority_trials.inc"
#include "conflict_trials.inc"
#include "blockage_trials.inc"
#include "reachable_trials.inc"
#include "dependency_trials.inc"
#include "inheritance_trials.inc"
#include "hybrid_trials.inc"
#include "decision_trials.inc"
#include "task_priority_trials.inc"
#include "yield_survey.inc"
#include "yield_control.inc"
#include "control_trials.inc"
#include "bottleneck_trials.inc"
#include "site_replay.inc"
#include "site_preview.inc"
#include "preview_audit.inc"
#include "cycle_trials.inc"
#include "detour_trials.inc"
#include "prediction_trials.inc"
#include "long_cycle_trials.inc"
#include "swap_inputs.inc"
#include "swap_trials.inc"
#include "wave_trials.inc"
#include "branch_trace.inc"
#include "slack_trials.inc"
#include "wait_trials.inc"
#include "order_trials.inc"
#include "horizon_trials.inc"
#include "stability_trials.inc"
#include "mechanism_trials.inc"
#include "long_wait_trials.inc"
#include "onset_trials.inc"
#include "adaptive_policy.inc"
#include "adaptive_trials.inc"
#include "yield_trace.inc"
#include "recheck_trials.inc"
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc==4 && std::string(argv[1])=="--recheck") {
            recheck_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--yield-trace") {
            yield_trace::run(argv[2]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--adaptive") {
            adaptive_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--wait-counter") {
            long_wait_trials::run(argv[2],std::stoi(argv[3]),true);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--onset") {
            onset_trials::run(argv[2],std::stoi(argv[3]));
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--long-wait") {
            long_wait_trials::run(argv[2],std::stoi(argv[3]));
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--mechanism") {
            mechanism_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--mechanism-trace") {
            stability_trials::run(argv[2],std::stoi(argv[3]),true);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--stability") {
            stability_trials::run(argv[2],std::stoi(argv[3]));
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--horizon") {
            horizon_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--order-study") {
            order_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--wait-trace") {
            wait_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==5 && std::string(argv[1])=="--slack-study") {
            slack_trials::run(argv[2],argv[3],argv[4]);
            return 0;
        }
        if (argc==5 && std::string(argv[1])=="--branch-trace") {
            branch_trace::run(argv[2],argv[3],argv[4]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--freeze-slack") {
            swap_inputs::freezeGroup(argv[2],"slack");
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--freeze-trace") {
            swap_inputs::freezeGroup(argv[2],"trace");
            return 0;
        }
        if (argc==6 && std::string(argv[1])=="--wave-example") {
            wave_trials::example(argv[2],argv[3],argv[4],std::stoi(argv[5]));
            return 0;
        }
        if (argc==5 && std::string(argv[1])=="--wave-study") {
            wave_trials::run(argv[2],argv[3],argv[4]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--freeze-wave") {
            swap_inputs::freezeGroup(argv[2],"replica");
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--freeze-swap") {
            swap_inputs::freeze(argv[2]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--site-swap") {
            swap_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==5 && std::string(argv[1])=="--long-cycle") {
            long_cycle::run(argv[2],argv[3],argv[4]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--predict-detour") {
            prediction_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--prediction-failures") {
            for (const std::string name:{"normal","stress","dense"})
                prediction_trials::inspectFailures(argv[2],name);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--detour") {
            detour_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--freeze-prediction") {
            for (const std::string s:{"normal","stress","dense"}) {
                const auto dir=std::filesystem::path(argv[2])/s;
                std::filesystem::create_directories(dir);
                std::ofstream out(dir/"inputs.csv");
                out<<detour_trials::manifest(detour_trials::cases(s!="normal",s=="dense",true));
                if (!out) throw std::runtime_error("input write failed");
            }
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--cycles") {
            cycle_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--preview-audit") {
            preview_audit::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--site-preview") {
            site_preview::run(argv[2],std::stoi(argv[3]));
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--site-replay") {
            site_replay::run(argv[2],std::stoi(argv[3]));
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--bottleneck") {
            bottleneck_trials::run(argv[2]);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--yield-control") {
            control_trials::run(argv[2],argv[3]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--yield-survey") {
            yield_survey::run(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--task-audit") {
            task_priority_trials::audit(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--task-priority") {
            task_priority_trials::run(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--decision-impact") {
            decision_trials::run(argv[2]);
            return 0;
        }
        if (argc==3 && (std::string(argv[1])=="--hybrid" || std::string(argv[1])=="--ablation")) {
            hybrid_trials::run(argv[2],std::string(argv[1])=="--ablation");
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--inheritance-audit") {
            inheritance_trials::audit(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--inheritance") {
            inheritance_trials::run(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--dependencies") {
            dependency_trials::run(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--reachable-yield") {
            reachable_trials::run(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--diagnose-blockage") {
            blockage_trials::run(argv[2]);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--conflicts") {
            conflict_trials::run(argv[2],conflict_trials::Study::Main);
            return 0;
        }
        if (argc==3 && std::string(argv[1])=="--conflict-audit") {
            conflict_trials::run(argv[2],conflict_trials::Study::Audit);
            return 0;
        }
        if (argc==4 && std::string(argv[1])=="--priority") {
            priority_trials::run(argv[2],std::stoi(argv[3]));
            return 0;
        }
        if (argc==3 && (std::string(argv[1])=="--impact" || std::string(argv[1])=="--impact-smoke")) {
            impact_trials::run(argv[2],std::string(argv[1])=="--impact-smoke");
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "--ordered") {
            compareYield(argv[2],std::stoi(argv[3]));
            return 0;
        }
        if (argc == 5 && std::string(argv[1]) == "--survey") {
            surveyStalls(argv[2], argv[3], std::stoi(argv[4]));
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "--compare-routing") {
            compareProtocol(argv[2], std::stoi(argv[3]), true);
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "--protocol-pibt") {
            compareProtocol(argv[2], std::stoi(argv[3]));
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "--compare-search") {
            compareSearch(argv[2], std::stoi(argv[3]));
            return 0;
        }
        if (argc == 3 && (std::string(argv[1]) == "--owners" || std::string(argv[1]) == "--owners-focus")) {
            const bool focus = std::string(argv[1]) == "--owners-focus";
            std::ofstream out(argv[2]);
            out << "groups,pct,seed,droplet,step,from_x,from_y,to_x,to_y,mode,owners,base_finish,finish,"
                   "last_event,first_search,failed_searches,limit_hits,arrival3,arrival4,start3,remaining,"
                   "decisions,total_ns,peak_ns,over250,searches,search_ns,search_peak_ns,search_over250\n";
            if (!focus) {
                probeOwners(out,9,100,1400,false);
                probeOwners(out,9,90,1500,false);
                probeOwners(out,9,70,1600,false);
                probeOwners(out,9,50,1700,false);
                probeOwners(out,15,70,1600,false);
            }
            probeOwners(out,25,70,1600,focus);
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--case46-replay") {
            const std::filesystem::path folder = argv[2];
            std::ofstream events(folder/"replay.csv");
            events << "mode,step,event,droplet,operation\n";
            const auto cfg = paper::caseForGroups(25).value();
            const auto branches = paper::outcomesFor(cfg,70,1600);
            const auto base = simulate(cfg, branches);
            const Site fault{8,{46,{52,2},{52,1}}};
            for (std::string mode : {"replan","retry"}) {
                delay_pilot::WitnessReplay replay(folder/"witness.csv",events,mode);
                auto run = simulate(cfg,branches,&base,&fault,mode=="retry",2000,nullptr,&replay);
                require(run.finish>135 && run.start.at(3)==135 && run.start.at(4)==135,
                        "witness did not finish the full protocol");
                events << mode << ',' << run.finish << ",protocol_complete,,\n";
            }
            require(events.good(), "cannot write witness replay");
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--case46") {
            const std::filesystem::path folder = argv[2];
            std::filesystem::create_directories(folder);
            std::ofstream trace(folder/"trace.csv"), snapshot(folder/"snapshot.csv");
            trace << "mode,step,droplet,module,goal,from,planned,actual,action,pair_searches,candidates,nearby_previous_to_current\n";
            snapshot << "mode,kind,id,point,previous_or_module_or_side,owners\n";
            const auto cfg = paper::caseForGroups(25).value();
            const auto branches = paper::outcomesFor(cfg,70,1600);
            const auto base = simulate(cfg, branches);
            const Site fault{8,{46,{52,2},{52,1}}};
            for (std::string mode : {"base","replan","retry"}) {
                for (int watch : {3,4,45,46}) {
                    delay_pilot::Case46 diagnosis{trace,snapshot,mode,RouteDecisionTrace{watch},{}};
                    auto run = simulate(cfg,branches,&base,mode=="base" ? nullptr : &fault,
                                        mode=="retry",2000,&diagnosis);
                    require(mode=="base" ? run.finish==129 : run.finish==-1 && run.last_protocol_event==128,
                            "different case46 outcome");
                }
            }
            require(trace.good() && snapshot.good(), "cannot write case46 diagnostics");
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--inspect") {
            std::ofstream out(argv[2]);
            out << "groups,pct,seed,droplet,step,mode,failed_to_x,failed_to_y,next_x,next_y,"
                   "base_arrival,base_start,base_finish,arrival,start,finish,last_protocol_event,"
                   "unfinished_routes_at_2000\n";
            inspect(out, 25, 70, 1600, 3, 6);
            inspect(out, 9, 100, 1400, 9, 11);
            inspect(out, 25, 70, 1600, 3, 13);
            inspect(out, 25, 70, 1600, 3, 9);
            inspect(out, 25, 70, 1600, 46, 8);
            require(out.good(), "cannot write inspection results");
            return 0;
        }
        if (argc != 2) throw std::invalid_argument("usage: protocol_delay [--inspect] results.csv");
        std::ofstream csv(argv[1]);
        csv << "groups,pct,seed,branches,droplet,destination,site,step,from_x,from_y,to_x,to_y,"
               "base_arrival,base_start,base_finish,retry_arrival,retry_start,retry_finish,"
               "replan_arrival,replan_start,replan_finish,retry_same_move,replan_same_move,retry_accepted\n";
        workload(csv, 9, 100, 1400);
        workload(csv, 9, 90, 1500);
        workload(csv, 9, 70, 1600);
        workload(csv, 9, 50, 1700);
        workload(csv, 15, 70, 1600);
        workload(csv, 25, 70, 1600);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n'; return 1;
    }
}
