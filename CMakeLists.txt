cmake_minimum_required(VERSION 3.22)
project(KolektywClean VERSION 2.20.0 LANGUAGES C CXX)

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

# ---- DeepFilterNet3 bridge (Rust staticlib, MIT/Apache). Built in CI and passed as KC_DFN_LIB.
set(KC_DFN_LIB "" CACHE FILEPATH "Path to libkc_dfn.a (Rust). Empty = test stub")
if(KC_DFN_LIB)
    add_library(kc_dfn STATIC IMPORTED)
    set_target_properties(kc_dfn PROPERTIES IMPORTED_LOCATION "${KC_DFN_LIB}")
    target_include_directories(kc_dfn INTERFACE third_party/kc_dfn)
    if(APPLE)
        target_link_libraries(kc_dfn INTERFACE "-framework CoreFoundation" "-framework Security" "-framework Accelerate" resolv iconv)
    else()
        target_link_libraries(kc_dfn INTERFACE pthread dl m)
    endif()
    set(KC_HAVE_DFN 1)
else()
    message(WARNING "KC_DFN_LIB not set: building with the test stub (NO neural network)")
    add_library(kc_dfn STATIC tests/kc_dfn_stub.cpp)
    target_include_directories(kc_dfn PUBLIC third_party/kc_dfn)
    set_target_properties(kc_dfn PROPERTIES POSITION_INDEPENDENT_CODE ON)
    set(KC_HAVE_DFN 0)
endif()

find_package(Threads REQUIRED)
add_library(kc_engine STATIC Source/CleanEngine.cpp)
target_include_directories(kc_engine PUBLIC Source)
target_link_libraries(kc_engine PUBLIC kc_dfn Threads::Threads)
target_compile_definitions(kc_engine PUBLIC KC_HAVE_DFN=${KC_HAVE_DFN})
set_target_properties(kc_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    target_compile_options(kc_engine PRIVATE -O3)
endif()

juce_add_plugin(KolektywClean
    COMPANY_NAME "Kolektyw"
    BUNDLE_ID "pl.kolektyw.clean"
    PLUGIN_MANUFACTURER_CODE Klkt
    PLUGIN_CODE KCln
    FORMATS VST3
    PRODUCT_NAME "Kolektyw Clean"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Fx Restoration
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
    target_include_directories(EngineTests PRIVATE third_party/kc_dfn)
    target_compile_definitions(EngineTests PRIVATE KC_HAVE_DFN=${KC_HAVE_DFN})

    juce_add_console_app(PluginTests PRODUCT_NAME "PluginTests")
    target_sources(PluginTests PRIVATE tests/PluginTests.cpp ${KC_SOURCES})
    target_compile_definitions(PluginTests PRIVATE
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="Kolektyw Clean" JucePlugin_VersionString="${PROJECT_VERSION}" KC_TEST_BUILD=1)
    target_link_libraries(PluginTests PRIVATE kc_engine juce::juce_audio_utils juce::juce_dsp
        juce::juce_recommended_config_flags)
endif()
