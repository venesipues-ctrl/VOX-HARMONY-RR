cmake_minimum_required(VERSION 3.22)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(VoxHarmonyRR VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(juce)
juce_add_plugin(VoxHarmonyRR
    COMPANY_NAME "RR" PLUGIN_MANUFACTURER_CODE Rraa PLUGIN_CODE Vhrr
    FORMATS VST3 PRODUCT_NAME "Vox Harmony RR" IS_SYNTH FALSE VST3_CATEGORIES Fx "Pitch Shift")
target_sources(VoxHarmonyRR PRIVATE Source/Plugin.cpp)
target_compile_definitions(VoxHarmonyRR PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(VoxHarmonyRR PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
