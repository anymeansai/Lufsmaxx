add_executable(lufsmaxx_tests main.cpp)
target_link_libraries(lufsmaxx_tests PRIVATE lufsmaxx_dsp)
add_test(NAME lufsmaxx_tests COMMAND lufsmaxx_tests)
