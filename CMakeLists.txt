cmake_minimum_required(VERSION 3.22)
project(RRMSpace VERSION 1.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(RRMSpace
  COMPANY_NAME "Rakib Rafi Music"
  PLUGIN_MANUFACTURER_CODE Rrmu
  PLUGIN_CODE Rspc
  FORMATS VST3
  PRODUCT_NAME "RRM Space")
target_sources(RRMSpace PRIVATE Source/Plugin.cpp)
target_compile_definitions(RRMSpace PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(RRMSpace PRIVATE juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags)
