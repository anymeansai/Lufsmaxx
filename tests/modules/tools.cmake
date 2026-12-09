# Offline tools: WAVE and JSON I/O, tuning/settings <-> JSON, the renderer (library target in tools/).
add_executable(test_tools ${CMAKE_SOURCE_DIR}/tests/test_tools.cpp)
target_link_libraries(test_tools PRIVATE lufsmaxx_tools lufsmaxx_dsp lufsmaxx_testutil lufsmaxx_warnings)
add_test(NAME test_tools COMMAND test_tools)
