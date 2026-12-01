include(sources.cmake)
list(TRANSFORM LUFSMAXX_DSP_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/src/")

add_library(lufsmaxx_dsp STATIC ${LUFSMAXX_DSP_SOURCES})
target_include_directories(lufsmaxx_dsp PUBLIC include)
target_compile_features(lufsmaxx_dsp PUBLIC cxx_std_20)

# Warning set shared by the library and its tests.
add_library(lufsmaxx_warnings INTERFACE)
if(MSVC)
    target_compile_options(lufsmaxx_warnings INTERFACE /W4)
else()
    target_compile_options(lufsmaxx_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()
target_link_libraries(lufsmaxx_dsp PRIVATE lufsmaxx_warnings)
