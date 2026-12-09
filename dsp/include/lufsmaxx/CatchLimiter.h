#pragma once

#include <vector>

#include "lufsmaxx/Envelope.h"
#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/DelayLine.h"

namespace lufsmaxx {

struct TruePeakTuning
{
    int oversample = 8;         ///< interpolation factor (2, 4 or 8). 4x reads peaks near Nyquist up to ~0.7 dB low.
    int tapsPerPhase = 64;      ///< polyphase FIR length per phase (even). Short filters cannot see the top of the band.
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
    // Polyphase interpolation. Phase p (1 .. oversample-1) is the point p/oversample of the way from
    // input sample n-L-1 to n-L. The taps are stored tap-major: row i holds tap i of every phase in
    // lanes 0 .. phases-1 (zero above), rows ordered to meet the history from the oldest sample to the
    // newest. All points of one sample are then built side by side, one history sample at a time,
    // which vectorises.
    std::vector<float> coeffs_;
    std::vector<float> history_;    ///< the last span_ inputs, stored twice so every window is contiguous
    int phases_ = 0;                ///< interpolated points per input sample: oversample - 1
    int taps_ = 0;                  ///< taps per phase
    int span_ = 0;                  ///< inputs kept: taps_ + 1 (the window and the newest sample)
    int pos_ = 0;                   ///< where the next input goes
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
    /** One chunk of at most maxBlock_ samples, starting at `offset`. Returns its largest gain reduction. */
    float processChunk (float* const* io, int offset, int numSamples) noexcept;

    struct Channel
    {
        TruePeakDetector truePeak;  ///< always runs, so the latency does not depend on the switch
        DelayLine peakAlign;        ///< the input delayed by the detector's latency: sample peak and audio
        DelayLine audio;            ///< the rest of the audio delay: the envelope's look-ahead
    };

    Channel channels_[kMaxChannels];
    LookaheadEnvelope envelope_;
    std::vector<float> scratch_;    ///< per channel a true-peak row and an aligned-audio row, then the demand row
    int numChannels_ = 0;
    int maxBlock_ = 0;
    float marginDb_ = 0;
    bool truePeakOn_ = false;
    int latency_ = 0;
    float lastGr_ = 0;
};

} // namespace lufsmaxx
