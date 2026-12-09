# Frequency-domain primitives: RealFft, window functions, half-band 4x oversampler.
lufsmaxx_test(test_util_freq
    SOURCES test_util_freq.cpp
    DSP util/Fft.cpp util/Window.cpp util/Oversampler.cpp)
