cmake_minimum_required(VERSION 3.16)
project(passing_bay_original LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(DMF_V132_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../../v1.32" CACHE PATH
    "Path to the unmodified v1.32 source directory")
add_subdirectory("${DMF_V132_SOURCE}" v132 EXCLUDE_FROM_ALL)

add_executable(dmf_passing_bay_original ../passing_bay_experiment.cpp)
target_compile_definitions(dmf_passing_bay_original PRIVATE DMF_PASSING_BAY_ORIGINAL)
target_link_libraries(dmf_passing_bay_original PRIVATE dmf_core)
add_executable(dmf_multi_passing_original ../multi_passing_experiment.cpp ../router_workload.cpp)
target_compile_definitions(dmf_multi_passing_original PRIVATE DMF_PASSING_BAY_ORIGINAL)
target_link_libraries(dmf_multi_passing_original PRIVATE dmf_core)

add_executable(dmf_shared_bay_original ../shared_bay_diagnosis.cpp)
target_compile_definitions(dmf_shared_bay_original PRIVATE DMF_PASSING_BAY_ORIGINAL)
target_link_libraries(dmf_shared_bay_original PRIVATE dmf_core)

foreach(target dmf_passing_bay_original dmf_multi_passing_original dmf_shared_bay_original)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()
