# Offline tools. Built together with the tests (LUFSMAXX_BUILD_TESTS).
#
#   lufsmaxx_tools     WAVE and JSON I/O, tuning/settings <-> JSON, the offline render.
#                      A static library so that tests/test_tools.cpp can link it.
#   lufsmaxx-render    the command-line renderer: lufsmaxx-render --help

add_library(lufsmaxx_tools STATIC
    Json.cpp
    WavFile.cpp
    Render.cpp)
target_include_directories(lufsmaxx_tools PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(lufsmaxx_tools PUBLIC cxx_std_20)
target_link_libraries(lufsmaxx_tools PUBLIC lufsmaxx_dsp PRIVATE lufsmaxx_warnings)

add_executable(lufsmaxx-render render_main.cpp)
target_link_libraries(lufsmaxx-render PRIVATE lufsmaxx_tools lufsmaxx_warnings)
