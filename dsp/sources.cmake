# Sources of the lufsmaxx_dsp library, relative to dsp/src.
# Module tests compile their own sources (see tests/modules/*.cmake); a module is added here
# once it is finished and reviewed.
set(LUFSMAXX_DSP_SOURCES
    Version.cpp
    Limiter.cpp
    Envelope.cpp
    PsychoModel.cpp
    Crossover.cpp
    BandAllocator.cpp
    Lift.cpp
    SoftClip.cpp
    Punch.cpp
    SpeedSelector.cpp
    CatchLimiter.cpp
    MultibandStage.cpp
    Loudness.cpp
    FittedTuning.cpp
    util/Fft.cpp
    util/Window.cpp
    util/Oversampler.cpp)
