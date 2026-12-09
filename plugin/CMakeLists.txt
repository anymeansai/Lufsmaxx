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
    COMPANY_COPYRIGHT "Copyright 2026 AnyMeans Audio. All rights reserved."
    COMPANY_WEBSITE "https://anymeansaudio.com"
    COMPANY_EMAIL "support@anymeansaudio.com"
    BUNDLE_ID "com.anymeans.lufsmaxx"
    PLUGIN_MANUFACTURER_CODE Anym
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

# Editor assets, embedded in the binary: the typefaces of the Ember look, Space Grotesk for labels
# and DM Mono for numbers (both SIL Open Font License 1.1, see assets/fonts/*-OFL.txt). Code reads
# them through the generated LufsMaxxAssets.h.
juce_add_binary_data(LufsMaxxAssets
    HEADER_NAME LufsMaxxAssets.h
    NAMESPACE LufsMaxxAssets
    SOURCES
        assets/fonts/SpaceGrotesk-Regular.ttf
        assets/fonts/SpaceGrotesk-Medium.ttf
        assets/fonts/SpaceGrotesk-SemiBold.ttf
        assets/fonts/DMMono-Light.ttf
        assets/fonts/DMMono-Regular.ttf
        assets/fonts/DMMono-Medium.ttf)

# Factory presets (presets/PresetManager.cpp reads them through LufsMaxxPresets.h). One XML file
# each; the file name order ("01-...", "02-...") is the order hosts and the editor list them in.
file(GLOB LUFSMAXX_FACTORY_PRESETS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/presets/*.xml")
list(SORT LUFSMAXX_FACTORY_PRESETS)
juce_add_binary_data(LufsMaxxPresets
    HEADER_NAME LufsMaxxPresets.h
    NAMESPACE LufsMaxxPresets
    SOURCES ${LUFSMAXX_FACTORY_PRESETS})
target_include_directories(LufsMaxx PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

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
        LUFSMAXX_ACTIVATION=$<BOOL:${LUFSMAXX_ACTIVATION}>
        # Update check (update/UpdateUI.cpp): 1 on, 0 left out.
        LUFSMAXX_UPDATE_CHECK=$<BOOL:${LUFSMAXX_UPDATE_CHECK}>
        # The store for licences and the update check (a string literal, no path).
        "LUFSMAXX_STORE_URL=\"${LUFSMAXX_STORE_URL}\"")

target_link_libraries(LufsMaxx
    PRIVATE
        lufsmaxx_dsp
        lufsmaxx_licence
        LufsMaxxAssets
        LufsMaxxPresets
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_cryptography
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(NOT LUFSMAXX_ACTIVATION)
    message(WARNING "LUFSMAXX_ACTIVATION is OFF: this plug-in has no licence check. Never ship this build.")
endif()

# The top-level CMakeLists.txt allows http:// only for a local test server.
if(LUFSMAXX_STORE_URL MATCHES "^http://")
    message(WARNING "LUFSMAXX_STORE_URL is ${LUFSMAXX_STORE_URL}: a local test server. Never ship this build.")
endif()

# GCC runs link-time optimisation on one core unless told otherwise (and says so at every link).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(LufsMaxx PUBLIC $<$<CONFIG:Release>:-flto=auto>)
endif()

# ---- Licence activation test (console app; no network, no real store) ---------------------------
if(LUFSMAXX_BUILD_TESTS)
    juce_add_console_app(lufsmaxx_activation_test PRODUCT_NAME "LufsMaxx Activation Test")
    target_sources(lufsmaxx_activation_test PRIVATE
        tests/ActivationTest.cpp
        src/activation/HttpTransport.cpp
        src/activation/LicenceManager.cpp)
    target_include_directories(lufsmaxx_activation_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(lufsmaxx_activation_test PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(lufsmaxx_activation_test
        PRIVATE
            lufsmaxx_licence
            monocypher
            juce::juce_core
            juce::juce_events
            juce::juce_cryptography
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME lufsmaxx_activation_test COMMAND lufsmaxx_activation_test)

    # Update check test (console app; a fake store, temporary user settings files: no network).
    juce_add_console_app(lufsmaxx_update_test PRODUCT_NAME "LufsMaxx Update Test")
    target_sources(lufsmaxx_update_test PRIVATE
        tests/UpdateTest.cpp
        src/update/UpdateRules.cpp
        src/update/UpdateSettings.cpp
        src/update/UpdateChecker.cpp)
    target_include_directories(lufsmaxx_update_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(lufsmaxx_update_test PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(lufsmaxx_update_test
        PRIVATE
            juce::juce_core
            juce::juce_events
            juce::juce_data_structures
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME lufsmaxx_update_test COMMAND lufsmaxx_update_test)

    # Plug-in test: parameters, presets, descriptions, state, the meter bridge, the update notice,
    # the About and settings switch, several editors sharing one update check, and the HTTP
    # transport on loopback, run against the real processor. It links the plug-in's shared code
    # (the LufsMaxx static library, which holds the JUCE modules too) and compiles with that
    # target's include paths and definitions, so the test sees exactly the classes the plug-in
    # ships.
    add_executable(lufsmaxx_plugin_test tests/PluginTest.cpp)
    add_dependencies(lufsmaxx_plugin_test LufsMaxx)
    target_include_directories(lufsmaxx_plugin_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        $<TARGET_PROPERTY:LufsMaxx,INCLUDE_DIRECTORIES>)
    target_compile_definitions(lufsmaxx_plugin_test PRIVATE
        $<TARGET_PROPERTY:LufsMaxx,COMPILE_DEFINITIONS>)
    target_compile_options(lufsmaxx_plugin_test PRIVATE
        $<TARGET_PROPERTY:LufsMaxx,COMPILE_OPTIONS>)
    # lufsmaxx_licence for its headers: the editor test removes the processor's licence, as a
    # build without activation has none, so no key-entry screen covers the editor.
    target_link_libraries(lufsmaxx_plugin_test PRIVATE LufsMaxx lufsmaxx_licence)
    add_test(NAME lufsmaxx_plugin_test COMMAND lufsmaxx_plugin_test)
    # The test program turns real update checks off itself; this is a second guard.
    set_tests_properties(lufsmaxx_plugin_test PROPERTIES ENVIRONMENT "LUFSMAXX_NO_UPDATE_CHECK=1")

    # Every binary must be free of the old store address; the plug-in binaries must hold the
    # configured one when something in them uses it (activation or the update check). Each list
    # goes in as one quoted argument: unquoted, only its first item would arrive.
    set(store_url_all "$<TARGET_FILE:LufsMaxx_VST3>" "$<TARGET_FILE:lufsmaxx_activation_test>"
        "$<TARGET_FILE:lufsmaxx_update_test>" "$<TARGET_FILE:lufsmaxx_plugin_test>")
    set(store_url_own "$<TARGET_FILE:LufsMaxx_VST3>")
    if(TARGET LufsMaxx_Standalone)
        list(APPEND store_url_all "$<TARGET_FILE:LufsMaxx_Standalone>")
        list(APPEND store_url_own "$<TARGET_FILE:LufsMaxx_Standalone>")
    endif()
    if(NOT (LUFSMAXX_ACTIVATION OR LUFSMAXX_UPDATE_CHECK))
        set(store_url_own "")   # nothing uses the address, so the binaries need not hold it
    endif()
    list(LENGTH store_url_all store_url_all_count)
    list(LENGTH store_url_own store_url_own_count)
    add_test(NAME lufsmaxx_store_url_test
        COMMAND ${CMAKE_COMMAND}
            "-DFILES=$<JOIN:${store_url_all},$<SEMICOLON>>" "-DEXPECTED=${store_url_all_count}"
            "-DOWN=$<JOIN:${store_url_own},$<SEMICOLON>>" "-DOWN_EXPECTED=${store_url_own_count}"
            "-DSTORE=${LUFSMAXX_STORE_URL}"
            -P "${PROJECT_SOURCE_DIR}/cmake/CheckStoreUrl.cmake")
endif()
