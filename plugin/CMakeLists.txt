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

# Editor assets, embedded in the binary: the Inter typeface (SIL Open Font License 1.1, see
# assets/fonts/Inter-OFL.txt). Code reads them through the generated LufsMaxxAssets.h.
juce_add_binary_data(LufsMaxxAssets
    HEADER_NAME LufsMaxxAssets.h
    NAMESPACE LufsMaxxAssets
    SOURCES
        assets/fonts/Inter-Regular.ttf
        assets/fonts/Inter-SemiBold.ttf)
target_include_directories(LufsMaxx PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

# ---- INTERIM: delete this block once dsp/sources.cmake lists Loudness.cpp -------------------------
# lufsmaxx::LoudnessMeter is implemented in dsp/src/Loudness.cpp, but that file is not part of the
# lufsmaxx_dsp library yet. Until it is, the plug-in compiles it itself. The check makes the line
# switch itself off the moment the library provides the meter, so nothing is ever built twice.
get_target_property(lufsmaxx_dsp_sources lufsmaxx_dsp SOURCES)
if(NOT "${lufsmaxx_dsp_sources}" MATCHES "Loudness\\.cpp")
    target_sources(LufsMaxx PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../dsp/src/Loudness.cpp")   # INTERIM
endif()
# ---- end of INTERIM block -------------------------------------------------------------------------

# JUCE 9 has no splash screen; defining JUCE_DISPLAY_SPLASH_SCREEN only produces a warning there,
# so it is deliberately not set.
target_compile_definitions(LufsMaxx
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=1
        JUCE_VST3_CAN_REPLACE_VST2=0
    PRIVATE
        # Both come from the top-level CMakeLists.txt.
        # Store product ID that licences are issued for (a string literal).
        "LUFSMAXX_PRODUCT_ID=\"${LUFSMAXX_PRODUCT_ID}\""
        # 1: licence activation is compiled in (release builds). 0: left out (development builds).
        LUFSMAXX_ACTIVATION=$<BOOL:${LUFSMAXX_ACTIVATION}>)

target_link_libraries(LufsMaxx
    PRIVATE
        lufsmaxx_dsp
        lufsmaxx_licence
        LufsMaxxAssets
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
