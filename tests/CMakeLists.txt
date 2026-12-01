# Test helpers (allocation guard).
add_library(lufsmaxx_testutil STATIC AllocGuard.cpp)
target_include_directories(lufsmaxx_testutil PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/dsp/include)
target_compile_features(lufsmaxx_testutil PUBLIC cxx_std_20)

# lufsmaxx_test(<name> SOURCES <test .cpp files, relative to tests/> DSP <dsp/src files the test needs>)
# A module test compiles the DSP sources it needs directly, so it does not depend on the state of
# the rest of the library.
function(lufsmaxx_test name)
    cmake_parse_arguments(T "" "" "SOURCES;DSP" ${ARGN})
    set(srcs "")
    foreach(s ${T_SOURCES})
        list(APPEND srcs "${CMAKE_SOURCE_DIR}/tests/${s}")
    endforeach()
    foreach(s ${T_DSP})
        list(APPEND srcs "${CMAKE_SOURCE_DIR}/dsp/src/${s}")
    endforeach()
    add_executable(${name} ${srcs})
    target_link_libraries(${name} PRIVATE lufsmaxx_testutil lufsmaxx_warnings)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

# One fragment per test in tests/modules/. Configure with -DLUFSMAXX_TEST_ONLY=<fragment name>
# to include just one (useful while other modules are still being written).
set(LUFSMAXX_TEST_ONLY "" CACHE STRING "Only include tests/modules/<name>.cmake")
if(LUFSMAXX_TEST_ONLY)
    include(modules/${LUFSMAXX_TEST_ONLY}.cmake)
else()
    file(GLOB LUFSMAXX_TEST_FRAGMENTS CONFIGURE_DEPENDS modules/*.cmake)
    foreach(f ${LUFSMAXX_TEST_FRAGMENTS})
        include(${f})
    endforeach()
endif()
