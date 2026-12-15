cmake_minimum_required(VERSION 3.16)
project(protocol_delay_owners LANGUAGES CXX)
add_subdirectory(benchmarks/protocol_delay_pilot)
set_target_properties(protocol_delay PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
