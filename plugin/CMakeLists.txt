set(LUFSMAXX_FORMATS VST3 Standalone)

juce_add_plugin(LufsMaxx
    COMPANY_NAME "AnyMeans Audio"
    BUNDLE_ID "com.anymeansaudio.lufsmaxx"
    PLUGIN_MANUFACTURER_CODE AnyM
    PLUGIN_CODE LfMx
    FORMATS ${LUFSMAXX_FORMATS}
    PRODUCT_NAME "LufsMaxx"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Dynamics Mastering
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL TRUE)

target_sources(LufsMaxx PRIVATE
    src/PluginProcessor.cpp
    src/PluginEditor.cpp)

target_compile_definitions(LufsMaxx PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0)

target_link_libraries(LufsMaxx
    PRIVATE
        lufsmaxx_dsp
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_cryptography
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
