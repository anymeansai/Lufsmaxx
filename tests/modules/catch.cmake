# TruePeakDetector and CatchLimiter. Needs the look-ahead envelope and the window design behind the
# interpolation filter; DelayLine, SlidingMax and HannSmoother are header-only.
lufsmaxx_test(test_catch
    SOURCES test_catch.cpp
    DSP CatchLimiter.cpp Envelope.cpp util/Window.cpp)
