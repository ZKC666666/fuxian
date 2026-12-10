cmake_minimum_required(VERSION 3.16)
project(pibt_reference LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(DMF_V136_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../../v1.36" CACHE PATH
    "Path to the unmodified v1.36 source directory")
add_subdirectory("${DMF_V136_SOURCE}" v136 EXCLUDE_FROM_ALL)

add_executable(dmf_pibt_reference ../pibt_experiment.cpp)
target_compile_definitions(dmf_pibt_reference PRIVATE DMF_PIBT_REFERENCE)
target_link_libraries(dmf_pibt_reference PRIVATE dmf_core)
if(MSVC)
  target_compile_options(dmf_pibt_reference PRIVATE /W4 /permissive- /EHsc)
else()
  target_compile_options(dmf_pibt_reference PRIVATE -Wall -Wextra -Wpedantic)
endif()
