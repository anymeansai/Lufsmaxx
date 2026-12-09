lufsmaxx_test(test_psycho SOURCES test_psycho.cpp DSP PsychoModel.cpp)

# The test source is compiled a second time with LUFSMAXX_TEST_PSYCHO_PLAIN_TU. That translation
# unit holds a copy of the model built with the refinements compiled out (in its own namespace),
# so the test can prove that refinements set to 0 are bit-identical to having no refinement code.
add_library(test_psycho_plain OBJECT ${CMAKE_SOURCE_DIR}/tests/test_psycho.cpp)
target_compile_definitions(test_psycho_plain PRIVATE LUFSMAXX_TEST_PSYCHO_PLAIN_TU=1)
target_link_libraries(test_psycho_plain PRIVATE lufsmaxx_testutil lufsmaxx_warnings)
target_sources(test_psycho PRIVATE $<TARGET_OBJECTS:test_psycho_plain>)
