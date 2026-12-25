cmake_minimum_required(VERSION 3.22)
project(MonoSynth VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 17)

# ИМЯ СИНТЕЗАТОРА И АВТОРА — поменяйте здесь (латиницей)
set(SYNTH_NAME "MY MONO")
set(MAKER_NAME "My Audio")

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(MonoSynth
  PRODUCT_NAME "${SYNTH_NAME}" COMPANY_NAME "${MAKER_NAME}"
  PLUGIN_MANUFACTURER_CODE Myau PLUGIN_CODE Mno1
  IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE
  FORMATS VST3 AU Standalone)
target_sources(MonoSynth PRIVATE Source/Synth.cpp)
target_compile_definitions(MonoSynth PUBLIC SYNTH_NAME="${SYNTH_NAME}"
  JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(MonoSynth PRIVATE juce::juce_audio_utils
  PUBLIC juce::juce_recommended_config_flags)
