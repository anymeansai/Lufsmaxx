# Crossover: linear-phase 4-band FIR split (partitioned FFT convolution).
lufsmaxx_test(test_crossover
    SOURCES test_crossover.cpp
    DSP Crossover.cpp util/Fft.cpp util/Window.cpp)
