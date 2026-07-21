# I-006 / C-004-T1 — JUCE scaffold (GPL) + Bounce VST3/Standalone
# JUCE pin: 8.0.4 via FetchContent (GPL option; program is GPLv3).

include(FetchContent)

set(BOUNCE_JUCE_TAG "8.0.4" CACHE STRING "Pinned JUCE release tag")

FetchContent_Declare(
  juce
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG        ${BOUNCE_JUCE_TAG}
  GIT_SHALLOW    TRUE
)
# GPL: do not enable proprietary splash / closed modules.
set(JUCE_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(JUCE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(juce)

juce_add_plugin(BouncePlugin
  COMPANY_NAME "Bounce Research"
  BUNDLE_ID "org.bounce.plugin"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT TRUE
  IS_MIDI_EFFECT TRUE
  EDITOR_WANTS_KEYBOARD_FOCUS TRUE
  # Keep artefacts under build/; do not install into ~/Library (sandbox/CI friendly).
  COPY_PLUGIN_AFTER_BUILD FALSE
  PLUGIN_MANUFACTURER_CODE Bnce
  PLUGIN_CODE Bnc1
  FORMATS VST3 AU Standalone
  PRODUCT_NAME "Bounce"
  # VST3 categories are a CMake list (joined with |). AU main type → 'aumi'.
  VST3_CATEGORIES Fx MIDI
  AU_MAIN_TYPE kAudioUnitType_MIDIProcessor
)

juce_generate_juce_header(BouncePlugin)

target_sources(BouncePlugin
  PRIVATE
    PluginProcessor.cpp
    PluginProcessor.hpp
    PluginEditor.cpp
    PluginEditor.hpp
    live_playback.cpp
    live_playback.hpp
    collision_midi.hpp
)

target_include_directories(BouncePlugin
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_definitions(BouncePlugin
  PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
  PRIVATE
    JUCE_STRICT_REFCOUNTEDPOINTER=1
)

target_link_libraries(BouncePlugin
  PRIVATE
    bounce-core
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_gui_basics
    juce::juce_gui_extra
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

bounce_apply_fp_determinism(BouncePlugin)

# Headless smoke (L-21 without display): live playback + JSON write.
add_executable(bounce-plugin-smoke
  smoke_main.cpp
  live_playback.cpp
)
target_include_directories(bounce-plugin-smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bounce-plugin-smoke PRIVATE bounce-core)
bounce_apply_fp_determinism(bounce-plugin-smoke)

# DIAG-STUCK-REBOUND: load bug001 fixture and dump per-ball timelines.
add_executable(bounce-plugin-bug001-diag
  bug001_diag_main.cpp
  live_playback.cpp
)
target_include_directories(bounce-plugin-bug001-diag PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bounce-plugin-bug001-diag PRIVATE bounce-core)
bounce_apply_fp_determinism(bounce-plugin-bug001-diag)
