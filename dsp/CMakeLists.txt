add_library(lufsmaxx_dsp STATIC
    src/Version.cpp)
target_include_directories(lufsmaxx_dsp PUBLIC include)
target_compile_features(lufsmaxx_dsp PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(lufsmaxx_dsp PRIVATE /W4)
else()
    target_compile_options(lufsmaxx_dsp PRIVATE -Wall -Wextra -Wpedantic)
endif()
