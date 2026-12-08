cmake_minimum_required(VERSION 3.22)
project(FanfareEPB3 VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# JUCE location
# ---------------------------------------------------------------------------
if(NOT DEFINED JUCE_ROOT)
    if(WIN32)
        set(JUCE_ROOT "C:/JUCE" CACHE PATH "Path to the JUCE checkout")
    elseif(EXISTS "$ENV{HOME}/JUCE")
        set(JUCE_ROOT "$ENV{HOME}/JUCE" CACHE PATH "Path to the JUCE checkout")
    elseif(EXISTS "/opt/homebrew/opt/juce")
        set(JUCE_ROOT "/opt/homebrew/opt/juce" CACHE PATH "Path to the JUCE checkout")
    else()
        set(JUCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/JUCE" CACHE PATH "Path to the JUCE checkout")
    endif()
endif()

if(NOT EXISTS "${JUCE_ROOT}/modules/juce_core/juce_core.h")
    message(FATAL_ERROR
        "JUCE not found at '${JUCE_ROOT}'.\n"
        "Pass -DJUCE_ROOT=<path-to-juce> or clone JUCE 8 into C:/JUCE.")
endif()

add_subdirectory("${JUCE_ROOT}" JUCE)

# ---------------------------------------------------------------------------
# Fanfare sources: the plugin compiles the SAME DSP headers as the app.
# Nothing here is copied or forked - these are the live files.
# ---------------------------------------------------------------------------
get_filename_component(FANFARE_APP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(FANFARE_SOURCE_DIR "${FANFARE_APP_DIR}/Source")
if(NOT EXISTS "${FANFARE_SOURCE_DIR}/Synth/B3/B3OrganProcessor.h")
    message(FATAL_ERROR
        "Could not find the Fanfare sources at '${FANFARE_SOURCE_DIR}'.\n"
        "This plugin is meant to sit in <fanfare>/plugin so it can compile the "
        "app's instrument headers directly.")
endif()

# ---------------------------------------------------------------------------
# Plugin target
# ---------------------------------------------------------------------------
set(FANFARE_PLUGIN_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND FANFARE_PLUGIN_FORMATS AU)
endif()

juce_add_plugin(FanfareEPB3
    PRODUCT_NAME                  "Fanfare EP-B3"
    COMPANY_NAME                  "Fanfare"
    BUNDLE_ID                     "com.fanfare.epb3"
    PLUGIN_MANUFACTURER_CODE      Fnfr
    PLUGIN_CODE                   Epb3
    FORMATS                       ${FANFARE_PLUGIN_FORMATS}
    IS_SYNTH                      TRUE
    NEEDS_MIDI_INPUT              TRUE
    NEEDS_MIDI_OUTPUT             FALSE
    IS_MIDI_EFFECT                FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS   FALSE
    COPY_PLUGIN_AFTER_BUILD       FALSE
    VST3_CATEGORIES               "Instrument"
)

target_sources(FanfareEPB3 PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_include_directories(FanfareEPB3 PRIVATE
    Source            # our JuceHeader.h shim must win
    ${FANFARE_SOURCE_DIR}
)

target_compile_definitions(FanfareEPB3 PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)

target_link_libraries(FanfareEPB3 PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
)

# ---------------------------------------------------------------------------
# Headless render test (compiles the same processor + editor sources).
# ---------------------------------------------------------------------------
enable_testing()

juce_add_console_app(FanfareEPB3_tests PRODUCT_NAME "FanfareEPB3_tests")

target_sources(FanfareEPB3_tests PRIVATE
    Tests/RenderTest.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_include_directories(FanfareEPB3_tests PRIVATE
    Source
    ${FANFARE_SOURCE_DIR}
)

target_compile_definitions(FanfareEPB3_tests PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)

target_link_libraries(FanfareEPB3_tests PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
)

add_test(NAME render COMMAND FanfareEPB3_tests)

# ---------------------------------------------------------------------------
# Loads the built .vst3 back through JUCE's VST3 host code.
# ---------------------------------------------------------------------------
juce_add_console_app(FanfareEPB3_vst3check PRODUCT_NAME "FanfareEPB3_vst3check")

target_sources(FanfareEPB3_vst3check PRIVATE Tests/Vst3LoadTest.cpp)

target_include_directories(FanfareEPB3_vst3check PRIVATE Source)

target_compile_definitions(FanfareEPB3_vst3check PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_MODAL_LOOPS_PERMITTED=0
)

target_link_libraries(FanfareEPB3_vst3check PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
)

add_test(NAME vst3_load
         COMMAND FanfareEPB3_vst3check
                 "$<TARGET_FILE_DIR:FanfareEPB3_VST3>/Fanfare EP-B3.vst3")
