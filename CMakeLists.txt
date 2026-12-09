cmake_minimum_required(VERSION 3.22)
project(KolektywClean VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
option(KC_BUILD_TESTS "Build offline tests" OFF)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)
endif()

# ---- RNNoise (BSD-3-Clause, Xiph.Org / Jean-Marc Valin), v0.1 model, gain-only API added
add_library(rnnoise_kc STATIC
    third_party/rnnoise/src/denoise.c
    third_party/rnnoise/src/celt_lpc.c
    third_party/rnnoise/src/kiss_fft.c
    third_party/rnnoise/src/pitch.c
    third_party/rnnoise/src/rnn.c
    third_party/rnnoise/src/rnn_data.c)
target_include_directories(rnnoise_kc PUBLIC third_party/rnnoise/include PRIVATE third_party/rnnoise/src)
set_target_properties(rnnoise_kc PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
if(MSVC)
    target_compile_options(rnnoise_kc PRIVATE /O2 /W0 /D_USE_MATH_DEFINES)
else()
    target_compile_options(rnnoise_kc PRIVATE -O3 -w)
    target_link_libraries(rnnoise_kc PUBLIC m)
endif()

add_library(kc_engine STATIC Source/CleanEngine.cpp)
target_include_directories(kc_engine PUBLIC Source)
target_link_libraries(kc_engine PUBLIC rnnoise_kc)
set_target_properties(kc_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    target_compile_options(kc_engine PRIVATE -O3)
endif()

juce_add_plugin(KolektywClean
    COMPANY_NAME "Kolektyw"
    BUNDLE_ID "pl.kolektyw.clean"
    PLUGIN_MANUFACTURER_CODE Klkt
    PLUGIN_CODE KCln
    FORMATS VST3 AU Standalone
    PRODUCT_NAME "Kolektyw Clean"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Fx Restoration
    AU_MAIN_TYPE kAudioUnitType_Effect
    COPY_PLUGIN_AFTER_BUILD FALSE)

set(KC_SOURCES Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_sources(KolektywClean PRIVATE ${KC_SOURCES})
target_compile_definitions(KolektywClean PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(KolektywClean PRIVATE kc_engine
    juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

if(KC_BUILD_TESTS)
    add_executable(EngineTests tests/EngineTests.cpp)
    target_link_libraries(EngineTests PRIVATE kc_engine)

    juce_add_console_app(PluginTests PRODUCT_NAME "PluginTests")
    target_sources(PluginTests PRIVATE tests/PluginTests.cpp ${KC_SOURCES})
    target_compile_definitions(PluginTests PRIVATE
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="Kolektyw Clean" KC_TEST_BUILD=1)
    target_link_libraries(PluginTests PRIVATE kc_engine juce::juce_audio_utils juce::juce_dsp
        juce::juce_recommended_config_flags)
endif()
