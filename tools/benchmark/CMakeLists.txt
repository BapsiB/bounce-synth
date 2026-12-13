cmake_minimum_required(VERSION 3.20)
project(bounce_measurements LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
get_filename_component(root ../.. ABSOLUTE)
include(${root}/config/fp-determinism.cmake)
set(core ${root}/src/core/bounce)
set(plugin ${root}/src/plugin)
add_library(measured STATIC
  ${core}/curve/polynomial.cpp ${core}/curve/bezier.cpp
  ${core}/numerics/double_double.cpp ${core}/engine/ballistic.cpp
  ${core}/engine/vca.cpp ${core}/engine/collision_sim.cpp
  ${plugin}/rt_collision.cpp ${plugin}/live_playback.cpp
  ${plugin}/host_transport.cpp ${plugin}/rt_engine.cpp)
target_include_directories(measured PUBLIC ${root}/src/core ${plugin})
bounce_apply_fp_determinism(measured)
add_executable(probe probe.cpp)
target_link_libraries(probe PRIVATE measured)
bounce_apply_fp_determinism(probe)
get_target_property(fp measured COMPILE_OPTIONS)
file(WRITE ${CMAKE_BINARY_DIR}/compiler.txt
  "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\n${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE}\n${fp}\n")

# Optional, uses the already cached doctest header. No FetchContent or JUCE.
if(DOCTEST_DIR)
  find_package(Threads REQUIRED)
  set(t ${root}/tests/plugin)
  add_executable(live-tests EXCLUDE_FROM_ALL
    ${t}/test_main.cpp ${t}/test_rt_collision.cpp ${t}/test_live_playback_rt.cpp
    ${t}/test_presolve.cpp ${t}/test_rt_engine.cpp ${t}/test_tempo.cpp
    ${core}/scenario/calibration_loader.cpp ${core}/scenario/rational.cpp)
  target_include_directories(live-tests PRIVATE ${DOCTEST_DIR})
  target_compile_definitions(live-tests PRIVATE BOUNCE_SOURCE_DIR="${root}")
  target_link_libraries(live-tests PRIVATE measured Threads::Threads)
  bounce_apply_fp_determinism(live-tests)
endif()
