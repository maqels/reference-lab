cmake_minimum_required(VERSION 3.22)
project(ReferenceLab VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/JUCE" CACHE PATH "Path to JUCE")
add_subdirectory(${JUCE_DIR} JUCE)

if(APPLE)
  set(RL_FORMATS AU VST3)
else()
  set(RL_FORMATS VST3)
endif()

juce_add_plugin(ReferenceLab
  COMPANY_NAME "maqel"
  BUNDLE_ID "com.maqel.referencelab"
  PLUGIN_MANUFACTURER_CODE Mqel
  PLUGIN_CODE Rflb
  FORMATS ${RL_FORMATS}
  PRODUCT_NAME "Reference Lab"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
  AU_MAIN_TYPE kAudioUnitType_Effect
  VST3_CATEGORIES Fx Analyzer)

target_sources(ReferenceLab PRIVATE
  Source/PluginProcessor.cpp
  Source/PluginEditor.cpp)

target_compile_definitions(ReferenceLab PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(ReferenceLab
  PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

option(RL_BUILD_TESTS "Build the offline test harness" OFF)
if(RL_BUILD_TESTS)
  juce_add_console_app(RLTest PRODUCT_NAME "RLTest")
  target_sources(RLTest PRIVATE test/Test.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
  target_compile_definitions(RLTest PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_MP3AUDIOFORMAT=1
    JucePlugin_Name="Reference Lab" JucePlugin_Build_Standalone=0 RL_TEST=1)
  target_link_libraries(RLTest PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endif()
