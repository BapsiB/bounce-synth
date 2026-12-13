# The engine is maintained as a separate local checkout.
set(BOUNCE_ENGINE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../bounce-engine"
    CACHE PATH "Path to the local bounce-engine source checkout")
get_filename_component(bounce_engine_source "${BOUNCE_ENGINE_SOURCE_DIR}"
                       ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
if(NOT EXISTS "${bounce_engine_source}/include/bounce/live/live_playback.hpp"
   OR NOT EXISTS "${bounce_engine_source}/CMakeLists.txt")
  message(FATAL_ERROR
    "bounce-engine checkout not found at '${bounce_engine_source}'. "
    "Place it beside bouncing-synth or set -DBOUNCE_ENGINE_SOURCE_DIR=/path/to/bounce-engine. "
    "The verified revision is 20911e6792c1da06ee88df9a502bf2443ff9739f.")
endif()
add_subdirectory("${bounce_engine_source}" "${CMAKE_BINARY_DIR}/bounce-engine")
