# The whole engine, through the lufsmaxx_dsp library, which holds every finished stage.
add_executable(test_engine ${CMAKE_SOURCE_DIR}/tests/test_engine.cpp)
target_link_libraries(test_engine PRIVATE lufsmaxx_dsp lufsmaxx_testutil lufsmaxx_warnings)
add_test(NAME test_engine COMMAND test_engine)
