cmake_minimum_required(VERSION 3.22)
project(ClarityXL VERSION 1.0.4 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Baseline build runs on every x64 CPU (SSE2). AVX2/FMA kernels are selected at runtime (SimdMath.h).
if(MSVC)
    add_compile_options(/Oi /Ot)
endif()

# JUCE location: -DJUCE_DIR=... or ./JUCE next to this file
if(NOT DEFINED JUCE_DIR)
    set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/JUCE")
endif()
add_subdirectory(${JUCE_DIR} juce_build)

juce_add_plugin(ClarityXL
    COMPANY_NAME "EasyAudio"
    PRODUCT_NAME "EasyAudio"   # formerly Clarity-XL (renamed in 1.0.0; plugin/manufacturer codes and CLAP ID unchanged)
    PLUGIN_MANUFACTURER_CODE Clrt
    PLUGIN_CODE Clxl
    FORMATS VST3 Standalone
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Restoration
)

# CLAP (1.5.4) via free-audio/clap-juce-extensions (MIT). -DCLARITY_CLAP=OFF to skip.
# -DCLAP_JUCE_EXTENSIONS_DIR=... uses a local checkout (with submodules), else a pinned commit is fetched.
option(CLARITY_CLAP "Build the CLAP plugin" ON)
if(CLARITY_CLAP)
    if(NOT DEFINED CLAP_JUCE_EXTENSIONS_DIR)
        include(FetchContent)
        FetchContent_Declare(clap_juce_extensions
            GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
            GIT_TAG 6da5b6dc5b3c342c99409410c2251c3f95a0b761
            GIT_SUBMODULES_RECURSE ON)
        FetchContent_GetProperties(clap_juce_extensions)
        if(NOT clap_juce_extensions_POPULATED)
            FetchContent_Populate(clap_juce_extensions)
        endif()
        set(CLAP_JUCE_EXTENSIONS_DIR ${clap_juce_extensions_SOURCE_DIR})
    endif()
    add_subdirectory(${CLAP_JUCE_EXTENSIONS_DIR} clap_juce_ext_build EXCLUDE_FROM_ALL)
    clap_juce_extensions_plugin(TARGET ClarityXL
        CLAP_ID "com.clarity-audio.clarity-xl"
        CLAP_FEATURES audio-effect restoration mastering mixing stereo)
endif()

target_sources(ClarityXL PRIVATE
    Source/SpectralEngine.cpp
    Source/Enhancer.cpp
    Source/MotionStage.cpp
    Source/Crossover.cpp
    Source/Shaper.cpp
    Source/TruePeakGuard.cpp
    Source/mmc/GainComputer.cpp
    Source/mmc/Detector.cpp
    Source/mmc/CompressorModels.cpp
    Source/StereoTools.cpp Source/AmbienceSide.cpp
    Source/CharacterChain.cpp
    Source/Analyzer.cpp
    Source/Loudness.cpp
    Source/TransientStage.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_compile_definitions(ClarityXL PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_XRANDR=0
    JUCE_USE_XINERAMA=0
    JUCE_USE_XCURSOR=0
    JUCE_USE_XSHM=0
)

if(UNIX AND NOT APPLE)
    # headless CI/test builds without ALSA/JACK dev packages
    target_compile_definitions(ClarityXL PUBLIC JUCE_ALSA=0 JUCE_JACK=0)
endif()

target_link_libraries(ClarityXL
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# Offline self-test (no GUI): null test, latency, reduction sanity
option(CLARITY_BUILD_TESTS "Build engine self-test" OFF)
if(CLARITY_BUILD_TESTS)
    if (MSVC)
        add_compile_definitions (_USE_MATH_DEFINES)   # M_PI for the tests
    endif()
    juce_add_console_app(ClarityEngineTest PRODUCT_NAME "ClarityEngineTest")
    target_sources(ClarityEngineTest PRIVATE Source/SpectralEngine.cpp Tests/EngineTest.cpp)
    juce_add_console_app(ClarityEnhanceTest PRODUCT_NAME "ClarityEnhanceTest")
    target_sources(ClarityEnhanceTest PRIVATE Source/Enhancer.cpp Source/MotionStage.cpp Source/Crossover.cpp Source/Shaper.cpp Source/mmc/GainComputer.cpp Source/mmc/Detector.cpp Source/mmc/CompressorModels.cpp Source/StereoTools.cpp Source/AmbienceSide.cpp Source/CharacterChain.cpp Tests/EnhanceTest.cpp)
    target_include_directories(ClarityEnhanceTest PRIVATE Source)
    target_compile_definitions(ClarityEnhanceTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClarityEnhanceTest PRIVATE juce::juce_dsp juce::juce_core PUBLIC juce::juce_recommended_config_flags)
    target_include_directories(ClarityEngineTest PRIVATE Source)
    target_compile_definitions(ClarityEngineTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClarityEngineTest PRIVATE juce::juce_dsp juce::juce_core
        PUBLIC juce::juce_recommended_config_flags)

    # 1.4.0: loudness meter + TRANSIENT stage (plain C++, no JUCE)
    add_executable(ClarityTransientTest Tests/TransientTest.cpp Source/Loudness.cpp Source/TransientStage.cpp)

    juce_add_console_app(ClarityLatencyProbe PRODUCT_NAME "ClarityLatencyProbe")
    target_sources(ClarityLatencyProbe PRIVATE Source/SpectralEngine.cpp Source/Enhancer.cpp Source/MotionStage.cpp Source/Crossover.cpp Source/Shaper.cpp Source/mmc/GainComputer.cpp Source/mmc/Detector.cpp Source/mmc/CompressorModels.cpp Source/StereoTools.cpp Source/AmbienceSide.cpp Source/CharacterChain.cpp Source/TransientStage.cpp Tests/LatencyProbe.cpp)
    target_include_directories(ClarityLatencyProbe PRIVATE Source)
    target_compile_definitions(ClarityLatencyProbe PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClarityLatencyProbe PRIVATE juce::juce_dsp juce::juce_core PUBLIC juce::juce_recommended_config_flags)

    juce_add_console_app(ClarityProbe PRODUCT_NAME "ClarityProbe")
    target_sources(ClarityProbe PRIVATE Source/SpectralEngine.cpp Tests/Probe.cpp)
    target_include_directories(ClarityProbe PRIVATE Source)
    target_compile_definitions(ClarityProbe PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClarityProbe PRIVATE juce::juce_dsp juce::juce_core PUBLIC juce::juce_recommended_config_flags)

    juce_add_gui_app(ClaritySnapshot PRODUCT_NAME "ClaritySnapshot")
    set_target_properties(ClaritySnapshot PROPERTIES WIN32_EXECUTABLE FALSE)   # has main() and prints results
    if (MSVC)
        target_link_options(ClaritySnapshot PRIVATE /STACK:16777216)   # the self-test keeps many processors on the stack (default: 1 MB)
    endif()
    target_sources(ClaritySnapshot PRIVATE Source/SpectralEngine.cpp Source/Enhancer.cpp Source/MotionStage.cpp Source/Crossover.cpp Source/Shaper.cpp Source/mmc/GainComputer.cpp Source/mmc/Detector.cpp Source/mmc/CompressorModels.cpp Source/StereoTools.cpp Source/AmbienceSide.cpp Source/CharacterChain.cpp Source/Analyzer.cpp Source/Loudness.cpp Source/TruePeakGuard.cpp Source/TransientStage.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Tests/Snapshot.cpp)
    target_include_directories(ClaritySnapshot PRIVATE Source)
    target_compile_definitions(ClaritySnapshot PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_ALSA=0 JUCE_JACK=0
        JUCE_USE_XRANDR=0 JUCE_USE_XINERAMA=0 JUCE_USE_XCURSOR=0 JUCE_USE_XSHM=0
        JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_Name="EasyAudio" JUCE_STANDALONE_APPLICATION=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(ClaritySnapshot PRIVATE juce::juce_audio_utils juce::juce_dsp
        PUBLIC juce::juce_recommended_config_flags)
endif()
