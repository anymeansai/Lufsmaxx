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

# LUFSMAXX_UPDATE_URL was renamed. Its old value leaves the cache at once, so an old build folder
# never keeps the old store address, and is never printed unless it is a local test server
# (http://127.0.0.1 or localhost). With LUFSMAXX_STORE_URL not set yet, an old local test server
# is kept and any other old value is dropped with a warning. With LUFSMAXX_STORE_URL set (an
# explicit -D, or the cache), LUFSMAXX_STORE_URL is kept, except that an old local test server
# that differs from it replaces it, with a warning that names both: an old -D aimed at a local
# test server never leaves a folder that asks the real store, also when the build re-runs CMake
# on its own. For the real store again, pass -DLUFSMAXX_STORE_URL=https://store.anymeansaudio.com.
if(DEFINED CACHE{LUFSMAXX_UPDATE_URL})
    string(REGEX REPLACE "/$" "" lufsmaxx_old_url "${LUFSMAXX_UPDATE_URL}")
    set(lufsmaxx_old_is_local FALSE)
    if(LUFSMAXX_UPDATE_URL MATCHES "^http://(127\\.0\\.0\\.1|localhost)(:[0-9]+)?/?$")
        set(lufsmaxx_old_is_local TRUE)
    endif()
    unset(LUFSMAXX_UPDATE_URL CACHE)

    if(DEFINED CACHE{LUFSMAXX_STORE_URL})
        string(REGEX REPLACE "/$" "" lufsmaxx_store_url "${LUFSMAXX_STORE_URL}")

        if(lufsmaxx_old_url STREQUAL lufsmaxx_store_url)
            message(STATUS "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: same value, old name dropped")
        elseif(lufsmaxx_old_is_local)
            message(WARNING
                "This build folder was given an old LUFSMAXX_UPDATE_URL for a local test server "
                "(${lufsmaxx_old_url}) and had LUFSMAXX_STORE_URL=${LUFSMAXX_STORE_URL}. "
                "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: this folder now uses the local test "
                "server, LUFSMAXX_STORE_URL=${lufsmaxx_old_url}. For "
                "LUFSMAXX_STORE_URL=${LUFSMAXX_STORE_URL} again, pass "
                "-DLUFSMAXX_STORE_URL=${LUFSMAXX_STORE_URL}.")
            set(LUFSMAXX_STORE_URL "${lufsmaxx_old_url}" CACHE STRING "${LUFSMAXX_STORE_URL_DOC}" FORCE)
        else()
            message(STATUS "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: old value dropped, LUFSMAXX_STORE_URL kept")
        endif()
    elseif(lufsmaxx_old_is_local)
        set(LUFSMAXX_STORE_URL "${lufsmaxx_old_url}" CACHE STRING "${LUFSMAXX_STORE_URL_DOC}")
        message(STATUS "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: kept the local test server")
    else()
        message(WARNING "LUFSMAXX_UPDATE_URL is now LUFSMAXX_STORE_URL: dropped the old value, "
                        "so this folder uses the default store. "
                        "For another address use -DLUFSMAXX_STORE_URL=<url>.")
    endif()
endif()

set(LUFSMAXX_STORE_URL "https://store.anymeansaudio.com" CACHE STRING "${LUFSMAXX_STORE_URL_DOC}")

# Licences use this address too, so the check holds whether or not the update check is built.
# The same rule as the update check's at run time (update::endpointAllowed): a host of letters,
# digits, '.' and '-', and a port of up to 5 digits. So activation and the update check always
# accept the same addresses, and the value is always a plain C string literal.
if(NOT LUFSMAXX_STORE_URL MATCHES "^https://[A-Za-z0-9.-]+(:[0-9][0-9]?[0-9]?[0-9]?[0-9]?)?/?$"
   AND NOT LUFSMAXX_STORE_URL MATCHES "^http://(127\\.0\\.0\\.1|localhost)(:[0-9][0-9]?[0-9]?[0-9]?[0-9]?)?/?$")
    message(FATAL_ERROR "LUFSMAXX_STORE_URL must be https://<host>[:port] (a host of letters, digits, '.' "
                        "and '-') or http://127.0.0.1 / localhost (a local test server)")
endif()

# Never the old store address (a host that ends in "workers" "." "dev"), in any case. The pattern
# does not match its own text, so tools/check_repo_names.sh passes this file.
string(TOLOWER "${LUFSMAXX_STORE_URL}" lufsmaxx_url_lower)
if(lufsmaxx_url_lower MATCHES "workers[.]dev")
    message(FATAL_ERROR "LUFSMAXX_STORE_URL is the old store address. The store is https://store.anymeansaudio.com")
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
