cmake_minimum_required(VERSION 3.22)

project(FrankensteinTracker2 VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

#  Fetch JUCE if it is not already present. Pin the version so a build now and a
#  build in six months produce the same plugin.
include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.4
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

#  MSVC compiles one file at a time unless told otherwise. /MP uses every core, which
#  shortens the build (and on a CI runner, the minutes it is billed for).
if(MSVC)
    add_compile_options(/MP)
endif()

juce_add_plugin(FrankensteinTracker2
    COMPANY_NAME              "Open Audio"
    IS_SYNTH                  TRUE
    NEEDS_MIDI_OUTPUT         TRUE
    NEEDS_MIDI_INPUT          TRUE
    IS_MIDI_EFFECT            FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD   FALSE
    PLUGIN_MANUFACTURER_CODE  Oaud
    PLUGIN_CODE               Ft2a
    FORMATS                   VST3
    PRODUCT_NAME              "FKStracker"
)

juce_generate_juce_header(FrankensteinTracker2)

#  The logo, built into the plugin (BinaryData::logo_png).
juce_add_binary_data(FKStrackerAssets SOURCES Source/Assets/logo.png)

target_sources(FrankensteinTracker2 PRIVATE
    Source/Processor.cpp
    Source/Editor.cpp
    Source/FxPanel.cpp
)

target_compile_definitions(FrankensteinTracker2 PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
)

target_link_libraries(FrankensteinTracker2 PRIVATE
    FKStrackerAssets
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)
