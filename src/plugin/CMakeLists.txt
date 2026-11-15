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
  # A pebble over a grassy sand bank, in grains of ink; re-render with tools/icon/make_icon.py.
  # JUCE makes the .icns from ICON_BIG, and uses ICON_SMALL (the plainer drawing) at 16 and 32 px.
  ICON_BIG "${CMAKE_SOURCE_DIR}/assets/icon/bounce_icon_1024.png"
  ICON_SMALL "${CMAKE_SOURCE_DIR}/assets/icon/bounce_icon_small.png"
  # VST3 categories are a CMake list (joined with |). AU main type → 'aumi'.
  VST3_CATEGORIES Fx MIDI
  AU_MAIN_TYPE kAudioUnitType_MIDIProcessor
)

juce_generate_juce_header(BouncePlugin)

# B5.7 (D35): the house type, IM Fell English (SIL OFL 1.1, assets/fonts/OFL.txt), built into
# the binary: no font is fetched or installed.
juce_add_binary_data(BounceFonts
  NAMESPACE BinaryData
  HEADER_NAME BinaryData.h
  SOURCES
    ${CMAKE_SOURCE_DIR}/assets/fonts/IMFeENrm28P.ttf
    ${CMAKE_SOURCE_DIR}/assets/fonts/IMFeENit28P.ttf
)

target_sources(BouncePlugin
  PRIVATE
    PluginProcessor.cpp
    PluginProcessor.hpp
    PluginEditor.cpp
    PluginEditor.hpp
    InkCanvas.cpp
    InkCanvas.hpp
    ink_look.cpp
    ink_parts.cpp
    ink_look.hpp
    reduced_motion.cpp
    reduced_motion.hpp
    perf_log.cpp
    perf_log.hpp
    live_playback.cpp
    live_playback.hpp
    collision_midi.hpp
    fp_env.hpp
    host_transport.cpp
    host_transport.hpp
    rt_buffers.hpp
    rt_collision.cpp
    rt_collision.hpp
    rt_engine.cpp
    rt_engine.hpp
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
    bounce-plugin-ink
    BounceFonts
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

# JUCE-free live core shared by the smoke, the diag tool and the plugin tests:
# playback, the real-time collision search (D37), the MIDI map and the RT hand-over.
add_library(bounce-plugin-live STATIC
  host_transport.cpp
  live_playback.cpp
  rt_collision.cpp
  rt_engine.cpp
)
target_include_directories(bounce-plugin-live PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bounce-plugin-live PUBLIC bounce-core)
bounce_apply_fp_determinism(bounce-plugin-live)

# B5.2: the ink buffer and the scene drawn in it (JUCE-free; the editor's InkCanvas holds
# them). Display only: nothing here reaches the MIDI.
add_library(bounce-plugin-ink STATIC
  ink_buffer.cpp
  ink_glow.cpp
  ink_scene.cpp
  ink_trace.cpp
)
target_include_directories(bounce-plugin-ink PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bounce-plugin-ink PUBLIC bounce-core)
bounce_apply_fp_determinism(bounce-plugin-ink)

# Real-time trap (B1.1): a dylib that interposes malloc/free/locks/I-O and counts the
# calls made by one armed thread. macOS only (dyld __interpose); a stub elsewhere.
add_library(bounce-rt-trap SHARED rt_trap/rt_trap.c)
target_include_directories(bounce-rt-trap PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/rt_trap)

# Headless smoke (L-21 without display): live playback + JSON write + RT trap run.
add_executable(bounce-plugin-smoke
  smoke_main.cpp
)
target_link_libraries(bounce-plugin-smoke PRIVATE bounce-plugin-live bounce-rt-trap)
bounce_apply_fp_determinism(bounce-plugin-smoke)

# B1.5: CPU budget of the audio path across buffer sizes and sample rates (not a ctest:
# timings depend on the machine; run it by hand, numbers go into the journal).
if(APPLE)
  add_executable(bounce-plugin-cpu cpu_bench_main.cpp)
  target_link_libraries(bounce-plugin-cpu PRIVATE bounce-plugin-live)
  bounce_apply_fp_determinism(bounce-plugin-cpu)
endif()

# DIAG-STUCK-REBOUND: load bug001 fixture and dump per-ball timelines.
add_executable(bounce-plugin-bug001-diag
  bug001_diag_main.cpp
)
target_link_libraries(bounce-plugin-bug001-diag PRIVATE bounce-plugin-live)
bounce_apply_fp_determinism(bounce-plugin-bug001-diag)

# Plugin-side unit and differential tests (doctest): the RT collision search against the
# frozen engine, cached playback, the MIDI emitter against C-003-T1's, the RT hand-over.
add_executable(bounce-plugin-tests
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_main.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_rt_collision.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_live_playback_rt.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_midi_emit.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_rt_engine.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_setup_state.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_host_params.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_transport.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_presolve.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_pitch_map.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_position_play.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_note_shape.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_tempo.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_ink.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_trace.cpp
  ${CMAKE_SOURCE_DIR}/tests/plugin/test_glow.cpp
)
target_link_libraries(bounce-plugin-tests PRIVATE bounce-plugin-live bounce-plugin-ink doctest::doctest)
target_include_directories(bounce-plugin-tests PRIVATE ${CMAKE_SOURCE_DIR}/tests/plugin)
target_compile_definitions(bounce-plugin-tests PRIVATE BOUNCE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
bounce_apply_fp_determinism(bounce-plugin-tests)
add_test(NAME bounce-plugin-tests COMMAND bounce-plugin-tests)

# B1.1: the real processor's processBlock under the RT trap, driven as JUCE's VST3/AU
# wrappers drive it. A console app with its own copy of the JUCE modules (macOS: the
# trap needs dyld interposing).
if(APPLE)
  juce_add_console_app(bounce-plugin-rt-check PRODUCT_NAME "bounce-plugin-rt-check")
  target_sources(bounce-plugin-rt-check
    PRIVATE
      rt_check_main.cpp
      PluginProcessor.cpp
      PluginEditor.cpp
      InkCanvas.cpp
      ink_look.cpp
      ink_parts.cpp
      reduced_motion.cpp
      perf_log.cpp
  )
  target_include_directories(bounce-plugin-rt-check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(bounce-plugin-rt-check
    PRIVATE
      JUCE_WEB_BROWSER=0
      JUCE_USE_CURL=0
      JUCE_STRICT_REFCOUNTEDPOINTER=1
  )
  target_link_libraries(bounce-plugin-rt-check
    PRIVATE
      bounce-plugin-live
      bounce-plugin-ink
      bounce-rt-trap
      BounceFonts
      juce::juce_audio_utils
      juce::juce_audio_processors
      juce::juce_gui_basics
      juce::juce_gui_extra
      juce::juce_recommended_config_flags
  )
  bounce_apply_fp_determinism(bounce-plugin-rt-check)
  add_test(NAME bounce-plugin-rt-check COMMAND bounce-plugin-rt-check)
endif()

# B5.2: what a frame of the ink canvas costs (the real processor and editor, no window,
# 100 balls, a fixed density). Not a ctest: timings depend on the machine; run it by hand,
# numbers go into the journal.
if(APPLE)
  juce_add_console_app(bounce-ink-bench PRODUCT_NAME "bounce-ink-bench")
  target_sources(bounce-ink-bench
    PRIVATE
      ink_bench_main.cpp
      PluginProcessor.cpp
      PluginEditor.cpp
      InkCanvas.cpp
      ink_look.cpp
      ink_parts.cpp
      reduced_motion.cpp
      perf_log.cpp
  )
  target_include_directories(bounce-ink-bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(bounce-ink-bench
    PRIVATE
      JUCE_WEB_BROWSER=0
      JUCE_USE_CURL=0
      JUCE_STRICT_REFCOUNTEDPOINTER=1
  )
  target_link_libraries(bounce-ink-bench
    PRIVATE
      bounce-plugin-live
      bounce-plugin-ink
      BounceFonts
      juce::juce_audio_utils
      juce::juce_audio_processors
      juce::juce_gui_basics
      juce::juce_gui_extra
      juce::juce_recommended_config_flags
  )
  bounce_apply_fp_determinism(bounce-ink-bench)
endif()

# B5.7: the editor's controls and type, headless: sizes 0.75–2×, every control on the Tab
# path and in the ink LookAndFeel, the view saved and restored, reduced motion.
if(APPLE)
  juce_add_console_app(bounce-editor-check PRODUCT_NAME "bounce-editor-check")
  target_sources(bounce-editor-check
    PRIVATE
      editor_check_main.cpp
      PluginProcessor.cpp
      PluginEditor.cpp
      InkCanvas.cpp
      ink_look.cpp
      ink_parts.cpp
      reduced_motion.cpp
      perf_log.cpp
  )
  target_include_directories(bounce-editor-check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(bounce-editor-check
    PRIVATE
      JUCE_MODAL_LOOPS_PERMITTED=1 # this tool only: to pump the view's timer (runDispatchLoopUntil)
      JUCE_WEB_BROWSER=0
      JUCE_USE_CURL=0
      JUCE_STRICT_REFCOUNTEDPOINTER=1
  )
  target_link_libraries(bounce-editor-check
    PRIVATE
      bounce-plugin-live
      bounce-plugin-ink
      BounceFonts
      juce::juce_audio_utils
      juce::juce_audio_processors
      juce::juce_gui_basics
      juce::juce_gui_extra
      juce::juce_recommended_config_flags
  )
  bounce_apply_fp_determinism(bounce-editor-check)
  add_test(NAME bounce-editor-check COMMAND bounce-editor-check)
endif()
