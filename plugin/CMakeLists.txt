# LufsMaxx plug-in targets (JUCE).
#
# Sources are globbed: drop a .cpp or .h anywhere under plugin/src and it is picked up at the next
# build, without editing this file.

# macOS ships as VST3 (AU is added later). Linux is the development platform and also gets the
# standalone app, which is handy for trying the plug-in without a host.
if(APPLE)
    set(LUFSMAXX_FORMATS VST3)
else()
    set(LUFSMAXX_FORMATS VST3 Standalone)
endif()

juce_add_plugin(LufsMaxx
    VERSION "${CMAKE_PROJECT_VERSION}"
    COMPANY_NAME "AnyMeans Audio"
    BUNDLE_ID "com.anymeansaudio.lufsmaxx"
    PLUGIN_MANUFACTURER_CODE AnyM
    PLUGIN_CODE LfMx
    FORMATS ${LUFSMAXX_FORMATS}
    PRODUCT_NAME "LufsMaxx"
    DESCRIPTION "Mastering limiter"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Dynamics Mastering
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL TRUE)

file(GLOB_RECURSE LUFSMAXX_PLUGIN_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h")

target_sources(LufsMaxx PRIVATE ${LUFSMAXX_PLUGIN_SOURCES})
target_include_directories(LufsMaxx PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

# Loudness meter switch. lufsmaxx::LoudnessMeter is declared in the DSP library before it is
# implemented, so the plug-in only uses it once its source file is part of lufsmaxx_dsp.
#   AUTO  on when the DSP library has a Loudness*.cpp source (the default)
#   ON    always (use this if the implementation lives in a file with another name)
#   OFF   never; the loudness readings then report silence
set(LUFSMAXX_LOUDNESS_METER "AUTO" CACHE STRING "Use lufsmaxx::LoudnessMeter in the plug-in: AUTO, ON or OFF")
set_property(CACHE LUFSMAXX_LOUDNESS_METER PROPERTY STRINGS AUTO ON OFF)

if(LUFSMAXX_LOUDNESS_METER STREQUAL "AUTO")
    get_target_property(lufsmaxx_dsp_sources lufsmaxx_dsp SOURCES)
    if("${lufsmaxx_dsp_sources}" MATCHES "Loudness[A-Za-z0-9_]*\\.cpp")
        set(LUFSMAXX_HAS_LOUDNESS_METER 1)
    else()
        set(LUFSMAXX_HAS_LOUDNESS_METER 0)
    endif()
elseif(LUFSMAXX_LOUDNESS_METER)
    set(LUFSMAXX_HAS_LOUDNESS_METER 1)
else()
    set(LUFSMAXX_HAS_LOUDNESS_METER 0)
endif()
message(STATUS "LufsMaxx plug-in: loudness meter ${LUFSMAXX_LOUDNESS_METER} -> LUFSMAXX_HAS_LOUDNESS_METER=${LUFSMAXX_HAS_LOUDNESS_METER}")

# JUCE 9 has no splash screen; defining JUCE_DISPLAY_SPLASH_SCREEN only produces a warning there,
# so it is deliberately not set.
target_compile_definitions(LufsMaxx
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=1
        JUCE_VST3_CAN_REPLACE_VST2=0
    PRIVATE
        # Store product ID for licence activation. Empty string = development build.
        "LUFSMAXX_PRODUCT_ID=\"${LUFSMAXX_PRODUCT_ID}\""
        LUFSMAXX_HAS_LOUDNESS_METER=${LUFSMAXX_HAS_LOUDNESS_METER})

target_link_libraries(LufsMaxx
    PRIVATE
        lufsmaxx_dsp
        lufsmaxx_licence
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_cryptography
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# GCC runs link-time optimisation on one core unless told otherwise (and says so at every link).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(LufsMaxx PUBLIC $<$<CONFIG:Release>:-flto=auto>)
endif()
