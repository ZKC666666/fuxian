cmake_minimum_required(VERSION 3.16)
project(am_dmf_two_layer_reproduction LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(dmf_core src/protocol.cpp src/dynamic_dag.cpp src/placement.cpp
                     src/upper_layer.cpp src/router.cpp src/pair_recovery.cpp src/parked_yield.cpp
                     src/pibt.cpp src/pibt_router.cpp src/priority_transfer.cpp src/cross_step.cpp src/cost_field_updater.cpp
                     src/execution_loop.cpp src/experiment_metrics.cpp
                     src/terminal_batch_plan.cpp src/batch_plan.cpp)
target_include_directories(dmf_core PUBLIC include)
find_package(Threads REQUIRED)
target_link_libraries(dmf_core PUBLIC Threads::Threads)

add_executable(am_dmf src/main.cpp src/parallel_protocol_demo.cpp)
target_link_libraries(am_dmf PRIVATE dmf_core)

add_executable(dmf_parallel_experiments src/parallel_experiments.cpp
                                        src/parallel_protocol_demo.cpp)
target_link_libraries(dmf_parallel_experiments PRIVATE dmf_core)

add_executable(dmf_paper_parallel_experiments src/paper_parallel_experiments.cpp
                                              src/paper_parallel_case.cpp
                                              src/paper_group_timeline.cpp
                                              src/paper_trial_config.cpp)
target_link_libraries(dmf_paper_parallel_experiments PRIVATE dmf_core)

add_executable(dmf_paper_table_ii src/paper_table_ii.cpp)
target_link_libraries(dmf_paper_table_ii PRIVATE dmf_core)

add_executable(dmf_custom_route src/custom_route.cpp src/custom_route_case.cpp)
target_link_libraries(dmf_custom_route PRIVATE dmf_core)
target_compile_definitions(dmf_custom_route PRIVATE
  DMF_DEFAULT_CASE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/examples/route_case.txt")

add_executable(dmf_runtime_tests tests/runtime_tests.cpp)
target_link_libraries(dmf_runtime_tests PRIVATE dmf_core)

add_executable(dmf_placement_tests tests/placement_tests.cpp)
target_link_libraries(dmf_placement_tests PRIVATE dmf_core)

add_executable(dmf_router_tests tests/router_tests.cpp)
target_link_libraries(dmf_router_tests PRIVATE dmf_core)

add_executable(dmf_pibt_tests tests/pibt_tests.cpp)
target_link_libraries(dmf_pibt_tests PRIVATE dmf_core)

add_executable(dmf_execution_tests tests/execution_tests.cpp)
target_link_libraries(dmf_execution_tests PRIVATE dmf_core)

add_executable(dmf_protocol_execution_tests tests/protocol_execution_tests.cpp)
target_link_libraries(dmf_protocol_execution_tests PRIVATE dmf_core)

add_executable(dmf_evacuation_tests tests/evacuation_tests.cpp)
target_link_libraries(dmf_evacuation_tests PRIVATE dmf_core)

add_executable(dmf_async_cost_field_tests tests/async_cost_field_tests.cpp)
target_link_libraries(dmf_async_cost_field_tests PRIVATE dmf_core)

add_executable(dmf_crossing_tests tests/crossing_tests.cpp)
target_link_libraries(dmf_crossing_tests PRIVATE dmf_core)

add_executable(dmf_full_protocol_tests tests/full_protocol_tests.cpp)
target_link_libraries(dmf_full_protocol_tests PRIVATE dmf_core)

add_executable(dmf_parallel_branch_tests tests/parallel_branch_tests.cpp)
target_link_libraries(dmf_parallel_branch_tests PRIVATE dmf_core)

add_executable(dmf_experiment_metrics_tests tests/experiment_metrics_tests.cpp)
target_link_libraries(dmf_experiment_metrics_tests PRIVATE dmf_core)

add_executable(dmf_paper_parallel_case_tests tests/paper_parallel_case_tests.cpp
                                             src/paper_parallel_case.cpp
                                             src/paper_group_timeline.cpp)
target_include_directories(dmf_paper_parallel_case_tests PRIVATE src)
target_link_libraries(dmf_paper_parallel_case_tests PRIVATE dmf_core)

add_executable(dmf_field_benchmark benchmarks/field_update_benchmark.cpp)
target_link_libraries(dmf_field_benchmark PRIVATE dmf_core)

add_executable(dmf_passing_bay_experiment benchmarks/passing_bay_experiment.cpp)
target_link_libraries(dmf_passing_bay_experiment PRIVATE dmf_core)

add_executable(dmf_multi_passing_experiment benchmarks/multi_passing_experiment.cpp benchmarks/router_workload.cpp)
target_link_libraries(dmf_multi_passing_experiment PRIVATE dmf_core)

add_executable(dmf_shared_bay_diagnosis benchmarks/shared_bay_diagnosis.cpp)
target_link_libraries(dmf_shared_bay_diagnosis PRIVATE dmf_core)

add_executable(dmf_pibt_experiment benchmarks/pibt_experiment.cpp)
target_link_libraries(dmf_pibt_experiment PRIVATE dmf_core)

add_executable(dmf_router_benchmark benchmarks/router_benchmark.cpp benchmarks/router_workload.cpp)
target_link_libraries(dmf_router_benchmark PRIVATE dmf_core)
target_compile_definitions(dmf_router_benchmark PRIVATE
  DMF_ROUTER_BENCHMARK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/benchmarks"
  DMF_ROUTER_DYNAMIC_CHECK_PATH="${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/table_vi_v1_21/corridor.txt")

foreach(target dmf_core am_dmf dmf_parallel_experiments
               dmf_paper_parallel_experiments dmf_paper_table_ii dmf_custom_route dmf_runtime_tests
               dmf_placement_tests dmf_router_tests dmf_pibt_tests dmf_execution_tests
               dmf_protocol_execution_tests dmf_evacuation_tests
               dmf_async_cost_field_tests dmf_crossing_tests
               dmf_full_protocol_tests dmf_parallel_branch_tests
               dmf_experiment_metrics_tests dmf_paper_parallel_case_tests
               dmf_field_benchmark dmf_router_benchmark dmf_passing_bay_experiment dmf_multi_passing_experiment
               dmf_shared_bay_diagnosis dmf_pibt_experiment)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()

enable_testing()
add_test(NAME runtime_tests COMMAND dmf_runtime_tests)
add_test(NAME placement_tests COMMAND dmf_placement_tests)
add_test(NAME router_tests COMMAND dmf_router_tests)
add_test(NAME pibt_tests COMMAND dmf_pibt_tests)
add_test(NAME passing_bay_retry_limit COMMAND dmf_passing_bay_experiment --self-check)
add_test(NAME router_benchmark_self_check COMMAND dmf_router_benchmark --self-check)
add_test(NAME router_benchmark_table_v COMMAND dmf_router_benchmark
         "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/table_v_v1_17/workloads.txt"
         table_v_benchmark_check.csv)
add_test(NAME router_benchmark_stall_regression COMMAND ${CMAKE_COMMAND}
         "-DBENCHMARK=$<TARGET_FILE:dmf_router_benchmark>"
         "-DWORKLOAD=${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/table_v_v1_18/a2_stall.txt"
         "-DTRACE=${CMAKE_CURRENT_BINARY_DIR}/router_stall_trace_check.csv"
         -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_router_stall.cmake")
add_test(NAME execution_tests COMMAND dmf_execution_tests)
add_test(NAME protocol_execution_tests COMMAND dmf_protocol_execution_tests)
add_test(NAME evacuation_tests COMMAND dmf_evacuation_tests)
add_test(NAME async_cost_field_tests COMMAND dmf_async_cost_field_tests)
add_test(NAME crossing_tests COMMAND dmf_crossing_tests)
add_test(NAME full_protocol_tests COMMAND dmf_full_protocol_tests)
add_test(NAME parallel_branch_tests COMMAND dmf_parallel_branch_tests)
add_test(NAME experiment_metrics_tests COMMAND dmf_experiment_metrics_tests)
add_test(NAME paper_parallel_case_tests COMMAND dmf_paper_parallel_case_tests)
add_test(NAME full_protocol_demo COMMAND am_dmf full)
add_test(NAME parallel_demo COMMAND am_dmf parallel)
add_test(NAME batch_demo COMMAND am_dmf batch)
add_test(NAME paper_parallel_scenario1 COMMAND dmf_paper_parallel_experiments
         paper_parallel_scenario1.csv)
add_test(NAME paper_table_iv_pilot COMMAND dmf_paper_parallel_experiments --table-iv-pilot)
add_test(NAME paper_table_iv_waste COMMAND dmf_paper_parallel_experiments
         --table-iv-pilot paper_table_iv_waste_check.txt OOOOOOOOW)
set_tests_properties(paper_table_iv_waste PROPERTIES PASS_REGULAR_EXPRESSION "outputs=8")
add_test(NAME paper_table_iv_3x3_output COMMAND dmf_paper_parallel_experiments
         --table-iv-pattern 3 OOOOOOOOO)
add_test(NAME paper_table_iv_3x3_waste COMMAND dmf_paper_parallel_experiments
         --table-iv-pattern 3 OOOOOOOOW)
add_test(NAME paper_table_iv_2x2_15 COMMAND dmf_paper_parallel_experiments
         --table-iv-scale 15 1 1400)
add_test(NAME paper_table_iv_2x2_25 COMMAND dmf_paper_parallel_experiments
         --table-iv-scale 25 1 1400)
add_test(NAME paper_parallel_seed1601 COMMAND dmf_paper_parallel_experiments --check-1601)
add_test(NAME paper_parallel_15_scenario1 COMMAND dmf_paper_parallel_experiments --groups 15)
add_test(NAME paper_parallel_25_scenario1 COMMAND dmf_paper_parallel_experiments --groups 25)
add_test(NAME paper_parallel_batch_comparison COMMAND dmf_paper_parallel_experiments
         --compare paper_parallel_batch_check.csv)
add_test(NAME paper_parallel_whole_batch COMMAND dmf_paper_parallel_experiments
         --batch-baseline paper_parallel_whole_batch_check.csv --group-timeline)
add_test(NAME paper_parallel_sensitivity
         COMMAND ${CMAKE_COMMAND}
         "-DEXPERIMENT=$<TARGET_FILE:dmf_paper_parallel_experiments>"
         "-DCSV=${CMAKE_CURRENT_BINARY_DIR}/paper_parallel_sensitivity_check.csv"
         -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_paper_sensitivity.cmake")
add_test(NAME paper_parallel_calibration COMMAND dmf_paper_parallel_experiments
         --calibrate "${CMAKE_CURRENT_SOURCE_DIR}/examples/table_i_calibration.txt"
         paper_parallel_calibration_check.csv 1)
add_test(NAME paper_table_ii_pilot COMMAND dmf_paper_table_ii
         --pilot paper_table_ii_pilot_check.csv)
add_test(NAME crossing_demo COMMAND am_dmf crossing)
add_test(NAME async_demo COMMAND am_dmf async)
add_test(NAME evacuation_demo COMMAND am_dmf evacuation)
add_test(NAME protocol_demo COMMAND am_dmf protocol)
add_test(NAME placement_demo COMMAND am_dmf placement)
add_test(NAME router_demo COMMAND am_dmf router)
add_test(NAME timed_demo COMMAND am_dmf timed)
add_test(NAME detour_demo COMMAND am_dmf detour)
add_test(NAME custom_route_demo COMMAND dmf_custom_route)
add_test(NAME custom_route_invalid
         COMMAND dmf_custom_route "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/route_case_invalid.txt")
add_test(NAME custom_route_timeout
         COMMAND dmf_custom_route "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/route_case_timeout.txt")
add_test(NAME custom_route_close_starts
         COMMAND dmf_custom_route "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/route_case_close_starts.txt")
set_tests_properties(custom_route_invalid custom_route_timeout custom_route_close_starts
                     PROPERTIES WILL_FAIL TRUE)
