cmake_minimum_required(VERSION 3.22)
project(KolektywCurve VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
option(KCV_BUILD_TESTS "Build offline tests" OFF)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)
endif()

juce_add_plugin(KolektywCurve
    COMPANY_NAME "Kolektyw"
    BUNDLE_ID "pl.kolektyw.curve"
    PLUGIN_MANUFACTURER_CODE Klkt
    PLUGIN_CODE KCrv
    FORMATS VST3
    PRODUCT_NAME "Kolektyw Curve"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Fx EQ
    COPY_PLUGIN_AFTER_BUILD FALSE)

set(KCV_SOURCES Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/CurveView.cpp)
target_sources(KolektywCurve PRIVATE ${KCV_SOURCES})
target_compile_definitions(KolektywCurve PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(KolektywCurve PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

if(KCV_BUILD_TESTS)
    juce_add_console_app(CurveTests PRODUCT_NAME "CurveTests")
    target_sources(CurveTests PRIVATE tests/CurveTests.cpp ${KCV_SOURCES})
    target_include_directories(CurveTests PRIVATE Source)
    target_compile_definitions(CurveTests PRIVATE
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="Kolektyw Curve" JucePlugin_VersionString="${PROJECT_VERSION}" KCV_TEST_BUILD=1)
    target_link_libraries(CurveTests PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)
endif()
