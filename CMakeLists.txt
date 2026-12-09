cmake_minimum_required(VERSION 3.22)

# Must be set before project(): oldest macOS the plug-in will load on.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Minimum macOS version")

project(LufsMaxx VERSION 0.4.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(LUFSMAXX_BUILD_PLUGIN "Build the JUCE plug-in targets" ON)
option(LUFSMAXX_BUILD_TESTS  "Build the DSP test-suite and tools" ON)
set(LUFSMAXX_JUCE_PATH "" CACHE PATH "Use a local JUCE checkout instead of downloading it")
set(LUFSMAXX_PRODUCT_ID "prod_VjZgSzuV1MR3rN" CACHE STRING "AnyMeans Store product ID that LufsMaxx licences are issued for")
option(LUFSMAXX_ACTIVATION "Compile the licence activation into the plug-in (release builds: ON)" ON)
option(LUFSMAXX_UPDATE_CHECK "Ask the AnyMeans store once a day whether a newer version is out (release builds: ON)" ON)
set(LUFSMAXX_UPDATE_URL "https://anymeans-store.selfiat-marketing.workers.dev" CACHE STRING
    "Store the update check asks (<url>/api/version?product=<id>). http:// works only for 127.0.0.1 or localhost (a local test server)")

add_subdirectory(third_party)
add_subdirectory(dsp)
add_subdirectory(licence)

if(LUFSMAXX_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    add_subdirectory(tools)
endif()

if(LUFSMAXX_BUILD_PLUGIN)
    if(LUFSMAXX_JUCE_PATH)
        add_subdirectory("${LUFSMAXX_JUCE_PATH}" "${CMAKE_BINARY_DIR}/_juce" EXCLUDE_FROM_ALL)
    else()
        include(FetchContent)
        FetchContent_Declare(JUCE
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG        9.0.6
            GIT_SHALLOW    TRUE)
        FetchContent_MakeAvailable(JUCE)
    endif()
    add_subdirectory(plugin)
endif()
