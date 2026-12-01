#pragma once

#include <vector>

#include "lufsmaxx/Envelope.h"
#include "lufsmaxx/Settings.h"

namespace lufsmaxx {

struct TruePeakTuning
{
    int oversample = 4;         ///< interpolation factor (4 or 8)
    int tapsPerPhase = 12;      ///< polyphase FIR length per phase (even)
    float kaiserBeta = 8.0f;

    template <class V> void visit (V&& v) { v ("oversample", oversample); v ("tapsPerPhase", tapsPerPhase); v ("kaiserBeta", kaiserBeta); }
};

/** For every input sample, the largest magnitude of the interpolated waveform around it.
    peakOut[n] describes input sample n - latency() and is never smaller than |x[n - latency()]|. */
class TruePeakDetector
{
public:
    void prepare (double sampleRate, const TruePeakTuning& tuning);
    void reset();
    int latency() const noexcept;
    void process (const float* x, float* peakOut, int numSamples) noexcept;

private:
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
};

struct CatchTuning
{
    EnvelopeShape shape { 0.001f, 0.0f, 0.1f };
    ActivityTuning activity;
    float truePeakMarginDb = 0.05f; ///< with True Peak on, the stage aims this far below the ceiling
    TruePeakTuning truePeak;

    template <class V> void visit (V&& v)
    {
        v ("holdSec", shape.holdSec); v ("releaseFastSec", shape.releaseFastSec); v ("releaseSlowSec", shape.releaseSlowSec);
        v.group ("activity", activity); v ("truePeakMarginDb", truePeakMarginDb); v.group ("truePeak", truePeak);
    }
};

/** Wideband, fully linked look-ahead limiter followed by a hard clip at +-1.0.
    After process() no sample exceeds 1.0 in magnitude. Latency is the same with True Peak on or off. */
class CatchLimiter
{
public:
    void prepare (double sampleRate, int numChannels, int maxBlockSize, const CatchTuning& tuning);
    void reset();
    int latency() const noexcept;
    void setTruePeak (bool on) noexcept;
    void process (float* const* io, int numSamples) noexcept;
    /** Largest gain reduction (dB, >= 0) applied in the last process() call. */
    float lastReductionDb() const noexcept;

private:
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
    float lastGr_ = 0;
};

} // namespace lufsmaxx
