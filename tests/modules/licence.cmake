# Licence keys, AMLIC1 licence text, base64/hex and the Ed25519 check (library target in licence/).
# Monocypher is linked directly as well: the test makes its own key pairs and signatures with it.
add_executable(test_licence ${CMAKE_SOURCE_DIR}/tests/test_licence.cpp)
target_link_libraries(test_licence PRIVATE lufsmaxx_licence lufsmaxx_testutil monocypher lufsmaxx_warnings)
add_test(NAME test_licence COMMAND test_licence)
