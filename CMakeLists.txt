cmake_minimum_required(VERSION 3.22)

project(OpenClapper VERSION 3.14.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/utf-8)
    add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(
            $<$<COMPILE_LANGUAGE:CXX>:/clang:-fdelayed-template-parsing>
            $<$<COMPILE_LANGUAGE:CXX>:/clang:-Wno-delayed-template-parsing-in-cxx20>)
    endif()
endif()

option(OC_BUILD_PLUGIN "Build the plugin" ON)
option(OC_BUILD_TESTS "Build the unit tests" ON)

include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/OpenAMSuite.cmake)

add_library(openclapper_core STATIC
    Source/Core/ClapSynth.cpp
    Source/Core/Effects.cpp
    Source/Core/ClapEngine.cpp)
target_include_directories(openclapper_core PUBLIC Source/Core)
set_target_properties(openclapper_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(openclapper_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> $<$<NOT:$<CONFIG:Debug>>:/clang:-O3>)
    else()
        target_compile_options(openclapper_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> $<$<NOT:$<CONFIG:Debug>>:/Oi> $<$<NOT:$<CONFIG:Debug>>:/Ot>)
    endif()
else()
    target_compile_options(openclapper_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O3>)
endif()

if(OC_BUILD_PLUGIN)
    FetchContent_Declare(juce
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.9
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)

    juce_add_binary_data(ClapperAssets SOURCES assets/clap-hand.svg)
    set_target_properties(ClapperAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)

    juce_add_plugin(OpenClapper
        VERSION "${PROJECT_VERSION}"
        COMPANY_NAME "Alan Marcero"
        BUNDLE_ID "com.alanmarcero.openclapper"
        PRODUCT_NAME "openClapper"
        PLUGIN_MANUFACTURER_CODE Amrc
        PLUGIN_CODE Oclp
        FORMATS VST3 AU LV2 Standalone
        LV2URI "https://github.com/alanmarcero/openClapper"
        VST3_CATEGORIES Instrument Drum Synth
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png")

    target_sources(OpenClapper PRIVATE
        Source/Plugin/Parameters.cpp
        Source/Plugin/Presets.cpp
        Source/Plugin/EdmLookAndFeel.cpp
        Source/Plugin/Controls.cpp
        Source/Plugin/Panels.cpp
        Source/Plugin/PluginProcessor.cpp
        Source/Plugin/PluginEditor.cpp
        Source/suite/ParameterUndo.cpp
        Source/suite/UserPresets.cpp
        Source/suite/PresetBrowser.cpp
        Source/suite/SuiteBar.cpp)

    target_include_directories(OpenClapper PRIVATE
        Source/Core
        Source/Plugin
        Source)

    target_compile_definitions(OpenClapper PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0)

    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(OpenClapper PRIVATE $<$<NOT:$<CONFIG:Debug>>:/clang:-O3>)
    endif()
    set(OC_LTO_FLAGS juce::juce_recommended_lto_flags)
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(OC_LTO_FLAGS "")
    endif()

    target_link_libraries(OpenClapper
        PRIVATE
            openclapper_core
            ClapperAssets
            juce::juce_audio_processors
            juce::juce_audio_utils
            juce::juce_gui_basics
        PUBLIC
            juce::juce_recommended_config_flags
            ${OC_LTO_FLAGS}
            juce::juce_recommended_warning_flags)

    openam_configure_audio_drivers(OpenClapper)
    openam_attach_low_latency_standalone(OpenClapper "${CMAKE_CURRENT_SOURCE_DIR}/Source/suite/LowLatencyStandaloneApp.cpp")
    openam_add_clap_target(OpenClapper "com.alanmarcero.openclapper" instrument drum synthesizer)
    openam_sign_macos_bundles(OpenClapper)
endif()

if(OC_BUILD_TESTS)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.9.1
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(Catch2)

    add_executable(openclapper_tests
        Tests/ClapSynthTests.cpp
        Tests/EffectsTests.cpp
        Tests/ClapEngineTests.cpp)

    target_include_directories(openclapper_tests PRIVATE Tests)
    target_link_libraries(openclapper_tests PRIVATE openclapper_core Catch2::Catch2WithMain)

    enable_testing()
    include(Catch)
    catch_discover_tests(openclapper_tests)

    if(OC_BUILD_PLUGIN)
        add_executable(openclapper_plugin_tests Tests/PluginTests.cpp Tests/SuiteTests.cpp)
        target_include_directories(openclapper_plugin_tests PRIVATE
            Source/Plugin Source/Core Source
            $<TARGET_PROPERTY:OpenClapper,INCLUDE_DIRECTORIES>)
        target_compile_definitions(openclapper_plugin_tests PRIVATE
            OPENCLAPPER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            $<TARGET_PROPERTY:OpenClapper,COMPILE_DEFINITIONS>)
        target_link_libraries(openclapper_plugin_tests PRIVATE OpenClapper Catch2::Catch2WithMain)
        catch_discover_tests(openclapper_plugin_tests)
    endif()
endif()
