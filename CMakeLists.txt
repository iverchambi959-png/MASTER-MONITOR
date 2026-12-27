cmake_minimum_required(VERSION 3.22)
project(MasterMonitor VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.14
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(JUCE)

set(MM_FORMATS VST3)
if(APPLE)
    list(APPEND MM_FORMATS AU)
endif()

juce_add_plugin(MasterMonitor
    PRODUCT_NAME "Master Monitor Analog Edition"
    COMPANY_NAME "Master Monitor Audio"
    BUNDLE_ID com.mastermonitor.analog
    PLUGIN_MANUFACTURER_CODE Mmon
    PLUGIN_CODE Mman
    FORMATS ${MM_FORMATS}
    VST3_CATEGORIES Fx Analyzer Mastering
    AU_MAIN_TYPE kAudioUnitType_Effect
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_WEB_BROWSER TRUE
    NEEDS_WEBVIEW2 TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE)

juce_add_binary_data(MasterMonitorUI SOURCES Source/UI/index.html)
set_target_properties(MasterMonitorUI PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_sources(MasterMonitor PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(MasterMonitor PUBLIC
    JUCE_WEB_BROWSER=1
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1)

target_link_libraries(MasterMonitor
    PRIVATE
        MasterMonitorUI
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
