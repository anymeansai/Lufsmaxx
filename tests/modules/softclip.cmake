# SoftClip (4x oversampled soft clipper). Needs the oversampler and the window design behind its filters;
# DelayLine is header-only.
lufsmaxx_test(test_softclip
    SOURCES test_softclip.cpp
    DSP SoftClip.cpp util/Oversampler.cpp util/Window.cpp)
