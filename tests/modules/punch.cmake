# Punch (transient emphasis). DelayLine, SlidingMax and HannSmoother are header-only, so its own source is all it needs.
lufsmaxx_test(test_punch SOURCES test_punch.cpp DSP Punch.cpp)
