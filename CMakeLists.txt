cmake_minimum_required(VERSION 3.22)
project(AppHost VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(AppHost
    PRODUCT_NAME "AppHost"
    COMPANY_NAME "MyPlugins"
    PLUGIN_MANUFACTURER_CODE Mypl
    PLUGIN_CODE Aphs
    FORMATS VST3
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE)

target_sources(AppHost PRIVATE Source/Plugin.cpp)
target_compile_definitions(AppHost PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(AppHost
    PRIVATE juce::juce_audio_utils comctl32
    PUBLIC juce::juce_recommended_config_flags)
