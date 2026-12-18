cmake_minimum_required(VERSION 3.22)
project(KolektywFET VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
option(FET_BUILD_TESTS "Build offline tests" OFF)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
elseif(DEFINED JUCE_DIR AND EXISTS "${JUCE_DIR}/CMakeLists.txt")
    add_subdirectory(${JUCE_DIR} juce)
else()
    include(FetchContent)
    FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)
endif()

juce_add_plugin(KolektywFET
    COMPANY_NAME "Kolektyw"
    BUNDLE_ID "pl.kolektyw.fet"
    PLUGIN_MANUFACTURER_CODE Klkt
    PLUGIN_CODE KFet
    FORMATS VST3
    PRODUCT_NAME "Kolektyw FET"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Fx Dynamics
    COPY_PLUGIN_AFTER_BUILD FALSE)

set(FET_SOURCES Source/PluginProcessor.cpp Source/PluginEditor.cpp)
set(FET_DEFS JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)
target_sources(KolektywFET PRIVATE ${FET_SOURCES})
target_include_directories(KolektywFET PRIVATE Source)
target_compile_definitions(KolektywFET PUBLIC ${FET_DEFS})
target_link_libraries(KolektywFET PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

if(FET_BUILD_TESTS)
    juce_add_console_app(FetTests PRODUCT_NAME "FetTests")
    target_sources(FetTests PRIVATE tests/FetTests.cpp ${FET_SOURCES})
    target_include_directories(FetTests PRIVATE Source)
    target_compile_definitions(FetTests PRIVATE ${FET_DEFS}
        JucePlugin_Name="Kolektyw FET" JucePlugin_VersionString="${PROJECT_VERSION}" FET_TEST_BUILD=1)
    target_link_libraries(FetTests PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)
endif()
