# Plugin formats: VST3 now. AU and AAX are added later by extending FORMATS
# (AAX also needs juce_set_aax_sdk_path and PACE signing).
set (VD_FORMATS VST3 CACHE STRING "Plugin formats to build (e.g. \"VST3;AU\")")

juce_add_plugin (VocalDenoiser
    PRODUCT_NAME "Vocal Denoiser"
    COMPANY_NAME "VocalDenoiserDev"            # TODO: replace with the distributor's name
    BUNDLE_ID "dev.vocaldenoiser.plugin"         # TODO: replace with your reverse-DNS id
    PLUGIN_MANUFACTURER_CODE Vdnd                # TODO: register your own 4-letter code
    PLUGIN_CODE Vdn1
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Restoration
    FORMATS ${VD_FORMATS})

target_sources (VocalDenoiser PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/Parameters.cpp
    Source/StateCodec.cpp)

target_compile_definitions (VocalDenoiser PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries (VocalDenoiser
    PRIVATE
        vd_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Plugin-level tests (state save / restore, threading). Linked against the plugin's shared code.
if (VD_BUILD_TOOLS)
    add_executable (vd_plugin_tests ${CMAKE_SOURCE_DIR}/tests/test_plugin.cpp)
    target_include_directories (vd_plugin_tests PRIVATE
        Source
        $<TARGET_PROPERTY:VocalDenoiser,INCLUDE_DIRECTORIES>)
    target_compile_definitions (vd_plugin_tests PRIVATE
        $<TARGET_PROPERTY:VocalDenoiser,COMPILE_DEFINITIONS>)
    target_link_libraries (vd_plugin_tests PRIVATE VocalDenoiser vd_dsp)
    add_test (NAME plugin COMMAND vd_plugin_tests)
endif()
