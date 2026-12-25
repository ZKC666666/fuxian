cmake_minimum_required(VERSION 3.16)
project(protocol_delay_pilot LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Instrument private copies; never edit the archived sources.
set(snapshot "${CMAKE_CURRENT_SOURCE_DIR}/../../versions/v1.38")
add_subdirectory("${snapshot}" snapshot EXCLUDE_FROM_ALL)
set(router "${snapshot}/src/router.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${router}")
file(READ "${router}" source)
set(anchor "            const int cost = clearing_approach ? -clearance : field_cost;")
string(FIND "${source}" "${anchor}" offset)
if(offset EQUAL -1)
  message(FATAL_ERROR "v1.38 legal-candidate selection point has changed")
endif()
string(REPLACE "${anchor}" "            if (delay_pilot::wantsRetry(droplet, current, candidate)) {
                chosen = candidate;
                break;
            }
${anchor}" source "${source}")
set(witness_anchor "        const auto leader = terminal_leaders.find(index(target));")
string(FIND "${source}" "${witness_anchor}" offset)
if(offset EQUAL -1)
  message(FATAL_ERROR "v1.38 module-target routing point has changed")
endif()
string(REPLACE "${witness_anchor}" "        if (delay_pilot::witness) {
            const Point next = delay_pilot::witness->at(droplet);
            if (evacuating || allowed_module != 9 || tasks_.at(droplet).module_id != 9 ||
                !legal(next, droplet, occupied) || upcomingBlocks(next, allowed_region) ||
                std::abs(next.x-current.x) + std::abs(next.y-current.y) > 1) {
                throw std::logic_error(\"unsafe or unexpected case46 witness command\");
            }
            occupied.planned[index(next)] = droplet;
            pending_.push_back({droplet, current, next});
            continue;
        }
${witness_anchor}" source "${source}")
string(REPLACE "if (pibt_gate_ == PibtGate::Eligible)"
  "if (!delay_pilot::costPrefix && pibt_gate_ == PibtGate::Eligible)" source "${source}")
set(pair "${snapshot}/src/pair_recovery.cpp")
set(loop "${snapshot}/src/execution_loop.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pair}" "${loop}")
function(replace_checked name anchor replacement)
  string(FIND "${${name}}" "${anchor}" offset)
  if(offset EQUAL -1)
    message(FATAL_ERROR "Missing instrumentation point: ${anchor}")
  endif()
  string(REPLACE "${anchor}" "${replacement}" result "${${name}}")
  set(${name} "${result}" PARENT_SCOPE)
endfunction()
# 仅对构建目录下的副本插入计时。未请求细分时，不读取额外的时钟。
function(wave_scope name anchor part)
  replace_checked(${name} "${anchor}"
    "${anchor}\n    wave_profile::Span wave_${part}(wave_profile::${part});")
  set(${name} "${${name}}" PARENT_SCOPE)
endfunction()
set(search_end "    if (detour.remaining.empty()) return std::nullopt;")
replace_checked(source "void Router::environmentChanged() {"
  "void Router::environmentChanged() {
    decision_probe::recordClear(detours_);")
replace_checked(source "    decision_probe::recordClear(detours_);\n    detours_.clear();"
  "    decision_probe::recordClear(detours_);
    if (wait_probe::active) wait_probe::active->update(detours_,tasks_,positions_);
    else detours_.clear();")
replace_checked(source "            if (!state.remaining.empty() && !(position == state.remaining.back())) state.remaining.clear();"
  "            if (wait_probe::active) wait_probe::active->feedback(tasks_.at(command.droplet),position,state.stationary);
            if (!state.remaining.empty() && !(position == state.remaining.back())) state.remaining.clear();")
set(source "#include \"wait_probe.hpp\"\n${source}")
replace_checked(source "                           !cycle && detour.stationary == 0 &&"
  "                           !cycle && (detour.stationary == 0 ||
                             (!stalled && wait_probe::active && wait_probe::active->eligible(droplet)
                               && allowed(target))) &&")
replace_checked(source "    blocked_ = std::move(next);"
  "    if (wait_probe::trace && wait_probe::active)
        wait_probe::trace->mapChange(wait_probe::active->tick,width_,blocked_,next);
    blocked_ = std::move(next);")
replace_checked(source "    detour.stationary = 0;\n    if (!allowed(target)) return std::nullopt;"
  "    if (immediate && detour.stationary>0) ++wait_probe::active->extra;
    if (wait_probe::trace && decision_probe::current)
        wait_probe::trace->checks.push_back({decision_probe::current->step,droplet,detour.stationary,cycle,immediate,allowed(target)});
    detour.stationary = 0;
    if (!allowed(target)) return std::nullopt;")
replace_checked(source "${search_end}"
  "    if (used_pibt_ && usesDetours()) decision_probe::afterSearch(droplet, immediate, detour.remaining);
${search_end}")
replace_checked(source "    if (!cycle && !stalled && !immediate) return std::nullopt;"
  "    if (!cycle && !stalled && !immediate) return std::nullopt;
    if (auto* log = cycle_probe::audit)
        log->attempts.push_back({log->tick,droplet,stalled,cycle,immediate,allowed(target)});")
# Only main-thread builds and the blocking wait enter these counters.
foreach(call IN ITEMS "    auto field = CostFieldUpdater::build(key, *field_snapshot_);"
                      "    field = CostFieldUpdater::build(key, *field_snapshot_);")
  replace_checked(source "${call}"
    "    swap_timing::Timer fieldTimer(&swap_timing::Stats::field_ns);
${call}
    fieldTimer.stop();")
endforeach()
replace_checked(source "        auto updated = field_updater_.wait(key, field_snapshot_->version);"
  "        swap_timing::Timer waitTimer(&swap_timing::Stats::wait_ns);
        auto updated = field_updater_.wait(key, field_snapshot_->version);
        waitTimer.stop();")
replace_checked(source "    const auto allowed = [&](Point p) {"
  "    swap_timing::Timer bfsTimer(&swap_timing::Stats::bfs_ns);
    const auto allowed = [&](Point p) {")
wave_scope(source "Router::addTasks(const std::vector<RoutingTask>& tasks) {" dispatch)
wave_scope(source "void Router::prepareUpcomingCrossings() {" crossing)
wave_scope(source "    const std::vector<unsigned char>& blocked) const {" components)
wave_scope(source "Router::planStep(RouteDecisionTrace* trace) {" plan)
wave_scope(source "Router::fieldFor(Point target, int allowed_module) {" field)
wave_scope(source "    const std::vector<MoveFeedback>& feedback) {" feedback)
replace_checked(source "        swap_timing::Timer waitTimer"
  "        wave_profile::Span wave_wait(wave_profile::wait);
        swap_timing::Timer waitTimer")
replace_checked(source "        waitTimer.stop();" "        waitTimer.stop();
        wave_wait.stop();")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/router.cpp" "#include \"wave_profile.hpp\"\n#include \"swap_timing.hpp\"\n#include \"retry_choice.hpp\"\n#include \"decision_probe.hpp\"\n#include \"cycle_probe.hpp\"\n${source}")
set(transfer "${snapshot}/src/priority_transfer.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${transfer}")
file(READ "${transfer}" transfer_source)
replace_checked(transfer_source "            tryRoot(i);"
  "            if (!decision_probe::omit(agents[i].droplet,true)) tryRoot(i);")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/priority_transfer.cpp" "#include \"decision_probe.hpp\"\n${transfer_source}")
file(READ "${pair}" pair_source)
replace_checked(pair_source "if (!upcoming_blockages_.empty() || !evacuation_targets_.empty())"
  "if (!evacuation_targets_.empty() || (!upcoming_blockages_.empty() &&
        !(delay_pilot::allowOwners && blockage_signature_.empty() && crossing_modules_.empty() &&
          delay_pilot::ownReservation(upcoming_blockages_, positions_, tasks_, pair_plan_))))")
replace_checked(pair_source "++pair_recovery_failures_;"
  "if (search.size() == search_limit) ++delay_pilot::limitHits;
    ++pair_recovery_failures_;")
set(dispatch "${CMAKE_CURRENT_SOURCE_DIR}/search_dispatch.inc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${dispatch}")
file(READ "${dispatch}" search_dispatch)
replace_checked(pair_source "    struct Node {" "${search_dispatch}\n    struct Node {")
replace_checked(pair_source "    constexpr std::size_t history_limit = 32;"
  "    if (delay_pilot::probe && delay_pilot::probe->active)
        return searchPair(droplets, start, occupied, 4096, trace);
    constexpr std::size_t history_limit = 32;")
replace_checked(pair_source "    seen.insert(key(start));"
  "    if (experiment) ++experiment->stats.stored;
    seen.insert(key(start));")
replace_checked(pair_source "        const auto first = candidates(state[0], 0);"
  "        if (experiment) ++experiment->stats.expanded;
        const auto first = candidates(state[0], 0);")
replace_checked(pair_source "                    search.push_back({next, node});"
  "                    if (experiment) ++experiment->stats.stored;
                    search.push_back({next, node});")
replace_checked(pair_source "            return replayPairStep(occupied, trace);\n        }\n        if (experiment)"
  "            if (experiment) experiment->stats.length = static_cast<int>(pair_plan_.size());
            return replayPairStep(occupied, trace);
        }
        if (experiment)")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/pair_recovery.cpp" "#include \"owner_probe.hpp\"\n#include \"joint_search.hpp\"\n${pair_source}")
file(READ "${loop}" loop_source)
replace_checked(loop_source "report.routing_tasks = upper_.placeReadyOperations();"
  "if (delay_pilot::timelineEnabled) report.ready_before_placement = dag_.readyOperations();
    report.routing_tasks = upper_.placeReadyOperations();")
replace_checked(loop_source "report.routing_microseconds = elapsedMicroseconds(routing_start);"
  "delay_pilot::routingNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - routing_start).count();
            report.routing_microseconds = delay_pilot::routingNs / 1000;
            if (StallObserver::current) StallObserver::current->observe(router_, report.step);")
replace_checked(loop_source "    report.step = ++step_count_;"
  "    report.step = ++step_count_;
    wave_profile::Step wave_step(report.step);")
wave_scope(loop_source "void ExecutionLoop::updateBlockages(StepReport& report) {" obstacles)
replace_checked(loop_source "    report.async_field_swaps ="
  "    if (wave_profile::active) wave_profile::active->newFields = report.new_cost_fields;
    report.async_field_swaps =")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/execution_loop.cpp" "#include \"wave_profile.hpp\"\n#include \"owner_probe.hpp\"\n#include \"stall_observer.hpp\"\n${loop_source}")
get_target_property(core_sources dmf_core SOURCES)
set(pibt_router "${snapshot}/src/pibt_router.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pibt_router}")
file(READ "${pibt_router}" pibt_source)
replace_checked(pibt_source "    std::vector<PibtAgent> agents;"
  "    if (conflict::beforeAssignment) (*conflict::beforeAssignment)(order);
    std::vector<PibtAgent> agents;")
# The priority-transfer reference assignment is inside inheritPriority.
# Neither observer nor cycle recovery (which may call soloPath) is charged here.
replace_checked(pibt_source "    if (usesInheritance()) inheritPriority(agents);"
  "    swap_timing::Timer assignmentTimer(&swap_timing::Stats::pibt_ns);
    if (usesInheritance()) inheritPriority(agents);")
replace_checked(pibt_source "const auto assigned = assignPibtStep(agents, geometry_);"
  "auto assigned = assignPibtStep(agents, geometry_);
    assignmentTimer.stop();
    if (assigned.complete && conflict::current) (*conflict::current)(agents, geometry_, assigned);")
replace_checked(pibt_source "    if (usesInheritance()) rememberClearance(assigned,agents);"
  "    if (cycle_probe::current) (*cycle_probe::current)(*this,agents,assigned);
    if (usesInheritance()) {
        swap_timing::Timer clearanceTimer(&swap_timing::Stats::pibt_ns);
        rememberClearance(assigned,agents);
    }")
wave_scope(pibt_source "void Router::planPibt(const Occupancy& occupied, RouteDecisionTrace* trace) {" candidates)
replace_checked(pibt_source "    swap_timing::Timer assignmentTimer"
  "    wave_candidates.stop();
    wave_profile::Span wave_assignment(wave_profile::assignment);
    swap_timing::Timer assignmentTimer")
replace_checked(pibt_source "    assignmentTimer.stop();" "    assignmentTimer.stop();
    wave_assignment.stop();")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/pibt_router.cpp" "#include \"wave_profile.hpp\"\n#include \"swap_timing.hpp\"\n#include \"cycle_probe.hpp\"\n#include \"conflict_hook.hpp\"\n${pibt_source}")
# Record candidates after the archived availability checks. No replica of
# the legality filter is used to decide where an operation can be moved.
foreach(unit placement upper_layer)
  set(file_path "${snapshot}/src/${unit}.cpp")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file_path}")
  file(READ "${file_path}" code)
  if(unit STREQUAL "placement")
    replace_checked(code "        if (has_unrelated_droplet) continue;"
      "        if (has_unrelated_droplet) continue;
        if (site_probe::active) site_probe::active->eligible.push_back(module);")
  else()
    replace_checked(code "    std::vector<RoutingTask> tasks;"
      "    const auto startPlacement=site_probe::timer ? site_probe::Clock::now() : site_probe::Clock::time_point{};
    std::vector<RoutingTask> tasks;")
    replace_checked(code "    return tasks;"
      "    auto* stats=site_probe::timer;
    if (stats && stats->tick==3 && stats->firstPair) {
        const auto begin=site_probe::Clock::now();
        const auto pair=stats->firstPair(tasks,positions_,upcomingBlockages());
        if (pair.first>=0) {
            auto& left=tasks.at(2*pair.first);
            auto& right=tasks.at(2*pair.second);
            auto& a=placements_.at(left.operation);
            auto& b=placements_.at(right.operation);
            if (!a.module || !b.module || a.running || b.running || !a.arrived.empty() ||
                !b.arrived.empty() || a.module->side!=b.module->side || left.operation==right.operation)
                throw std::logic_error(\"invalid initial module exchange\");
            chip_.release(a.module->id,left.operation);
            chip_.release(b.module->id,right.operation);
            std::swap(a.module,b.module);
            for (int k:{pair.first,pair.second}) {
                const auto op=tasks.at(2*k).operation;
                auto& p=placements_.at(op);
                chip_.reserve(p.module->id,op);
                const auto goals=targetsFor(dag_.operationType(op),*p.module,p.inputs.size());
                for (int slot=0;slot<2;++slot) {
                    auto& route=tasks.at(2*k+slot);
                    if (route.operation!=op || route.droplet!=p.inputs.at(slot))
                        throw std::logic_error(\"inconsistent input order\");
                    route.module_id=p.module->id;
                    route.target=goals.at(slot);
                    p.targets.at(route.droplet)=route.target;
                }
            }
        }
        stats->choiceNs=site_probe::elapsed(begin);
    }
    if (stats) stats->placement.push_back(site_probe::elapsed(startPlacement));
    return tasks;")
    replace_checked(code "        const auto module = chip_.nearestFree(positions, profile->second, occupied, dropletSide());"
      "        if (site_probe::active) site_probe::active->eligible.clear();
        auto module = chip_.nearestFree(positions, profile->second, occupied, dropletSide());
        if (site_probe::active && module) {
            site_probe::active->choose(operation, dag_.operation(operation).spec_id, positions, *inputs, *module, positions_, tasks, *this);
        }")
  endif()
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${unit}.cpp" "#include \"site_probe.hpp\"\n${code}")
endforeach()
list(REMOVE_ITEM core_sources src/placement.cpp src/upper_layer.cpp src/router.cpp src/pair_recovery.cpp src/execution_loop.cpp src/pibt_router.cpp src/priority_transfer.cpp)
list(TRANSFORM core_sources PREPEND "${snapshot}/")
foreach(unit router pair_recovery execution_loop pibt_router priority_transfer placement upper_layer)
  list(APPEND core_sources "${CMAKE_CURRENT_BINARY_DIR}/${unit}.cpp")
endforeach()
set_property(TARGET dmf_core PROPERTY SOURCES "${core_sources}")
target_include_directories(dmf_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(protocol_delay pilot.cpp "${snapshot}/src/paper_parallel_case.cpp")
set_property(SOURCE pilot.cpp APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/survey.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/ordered_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/impact_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/priority_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/priority_score.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/conflict_hook.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/conflict_order.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/conflict_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/blockage_probe.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/blockage_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/reachable_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/dependency_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/inheritance_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/hybrid_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/decision_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/task_priority_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/yield_survey.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/yield_control.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/control_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/bottleneck_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/site_replay.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/site_preview.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/preview_audit.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/cycle_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/detour_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/prediction_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/long_cycle_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/swap_inputs.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/swap_policy.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/swap_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/wave_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/branch_trace.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/slack_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/wait_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/order_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/horizon_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/horizon_model.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/stability_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/mechanism_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/long_wait_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/onset_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/adaptive_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/yield_trace.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/recheck_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/adaptive_policy.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/wait_probe.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/wave_profile.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/swap_timing.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/progress_detector.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/detour_prediction.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/detour_choices.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cycle_sensitivity.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/cycle_probe.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cycle_recovery.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/window_trace.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/window_policy.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/preview_score.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/site_probe.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/dependency_snapshot.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/stall_observer.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/survey_input.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/protocol_trials.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/bay_control.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/protocol_audit.hpp")
set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/execution_loop.cpp" APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/stall_observer.hpp")
target_include_directories(protocol_delay PRIVATE "${snapshot}/src")
target_link_libraries(protocol_delay PRIVATE dmf_core)
add_executable(preview_tests test_preview.cpp)
target_link_libraries(preview_tests PRIVATE dmf_core)
add_executable(cycle_tests test_cycles.cpp)
target_link_libraries(cycle_tests PRIVATE dmf_core)
