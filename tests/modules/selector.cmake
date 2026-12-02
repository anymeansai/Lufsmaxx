# SpeedSelector, with what it runs: EnvelopeBank, PsychoModel, RealFft and the Hann window.
# DelayLine and HannSmoother are header-only.
lufsmaxx_test(test_selector
    SOURCES test_selector.cpp
    DSP SpeedSelector.cpp Envelope.cpp PsychoModel.cpp util/Fft.cpp util/Window.cpp)
