# MultibandStage, with everything it wires together: Punch, SpeedSelector (and its ear model and
# FFT), Crossover, BandAllocator, the envelope banks and the true-peak detector from CatchLimiter.
lufsmaxx_test(test_multiband
    SOURCES test_multiband.cpp
    DSP MultibandStage.cpp Punch.cpp SpeedSelector.cpp Crossover.cpp BandAllocator.cpp CatchLimiter.cpp
        Envelope.cpp PsychoModel.cpp util/Fft.cpp util/Window.cpp)
