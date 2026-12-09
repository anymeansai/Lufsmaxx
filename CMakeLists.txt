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
set(LUFSMAXX_PRODUCT_ID "prod_VjZgSzuV1MR3rN" CACHE STRING "AnyMeans Audio store product ID that LufsMaxx licences are issued for")
option(LUFSMAXX_ACTIVATION "Compile the licence activation into the plug-in (release builds: ON)" ON)
option(LUFSMAXX_UPDATE_CHECK "Ask the AnyMeans Audio store once a day whether a newer version is out (release builds: ON)" ON)

# The one store address, for licences (activation) and the update check alike.
set(LUFSMAXX_STORE_URL_DOC
    "AnyMeans Audio store for licences and the update check (no path). http:// works only for 127.0.0.1 or localhost (a local test server)")

# LUFSMAXX_UPDATE_URL was renamed. A local test server in an old cache is kept, unless
# LUFSMAXX_STORE_URL is already set (an explicit -D, or the cache): that choice wins. Any other old
# value is dropped, so an old build folder never keeps the old store address.
if(DEFINED CACHE{LUFSMAXX_UPDATE_URL})
    if(DEFINED CACHE{LUFSMAXX_STORE_URL})
        message(STATUS "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: dropped the old value, LUFSMAXX_STORE_URL is set")
    elseif(LUFSMAXX_UPDATE_URL MATCHES "^http://(127\\.0\\.0\\.1|localhost)(:[0-9]+)?/?$")
        set(LUFSMAXX_STORE_URL "${LUFSMAXX_UPDATE_URL}" CACHE STRING "${LUFSMAXX_STORE_URL_DOC}")
        message(STATUS "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: kept the local test server")
    else()
        message(STATUS "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: dropped the old store address")
    endif()
    unset(LUFSMAXX_UPDATE_URL CACHE)
endif()

set(LUFSMAXX_STORE_URL "https://store.anymeansaudio.com" CACHE STRING "${LUFSMAXX_STORE_URL_DOC}")

# Licences use this address too, so the check holds whether or not the update check is built.
if(NOT LUFSMAXX_STORE_URL MATCHES "^https://[^/?#]+/?$"
   AND NOT LUFSMAXX_STORE_URL MATCHES "^http://(127\\.0\\.0\\.1|localhost)(:[0-9]+)?/?$")
    message(FATAL_ERROR "LUFSMAXX_STORE_URL must be https://<host> or http://127.0.0.1 / localhost (a local test server)")
endif()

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
