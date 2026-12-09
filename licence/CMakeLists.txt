# Licence parsing and offline verification. No JUCE here, so it can be unit-tested on its own.
add_library(lufsmaxx_licence STATIC src/Licence.cpp)
target_include_directories(lufsmaxx_licence PUBLIC include)
target_compile_features(lufsmaxx_licence PUBLIC cxx_std_20)
target_link_libraries(lufsmaxx_licence PRIVATE monocypher lufsmaxx_warnings)
