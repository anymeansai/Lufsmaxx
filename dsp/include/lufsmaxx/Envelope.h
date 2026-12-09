#pragma once

#include <cstddef>
#include <vector>

#include "lufsmaxx/util/DelayLine.h"
#include "lufsmaxx/util/HannSmoother.h"
#include "lufsmaxx/util/Math.h"
#include "lufsmaxx/util/SlidingMax.h"

namespace lufsmaxx {

/** Timing of one look-ahead envelope. See docs/DESIGN.md, "LookaheadEnvelope". */
struct EnvelopeShape
{
    float holdSec = 0.001f;         ///< half-window W; hold and attack windows span 2*round(W*fs)+1 samples
    float releaseFastSec = 0.0f;    ///< release time constant for isolated peaks (<= 0: instant)
    float releaseSlowSec = 0.08f;   ///< release time constant while limiting is sustained
};

/** How the envelope decides between the fast and the slow release. Shared by all candidates of a bank. */
struct ActivityTuning
{
    float riseSec = 0.04f;          ///< activity follower rise time constant
    float fallSec = 0.08f;          ///< activity follower fall time constant
    float floorDb = 0.0f;           ///< held demand above this counts as "limiting is active"

    template <class V> void visit (V&& v) { v ("riseSec", riseSec); v ("fallSec", fallSec); v ("floorDb", floorDb); }
};

/** Demand (dB, >= 0) in, smoothed gain reduction (dB, >= 0) out, with look-ahead.
    Guarantee: out[n] >= in[n - latency()].  Block-size invariant, no allocation in process(). */
class LookaheadEnvelope
{
public:
    /** alignSamples < 0: latency is the envelope's own 2*W. Otherwise the envelope is padded with a
        pure delay to exactly alignSamples (must be >= 2*W). */
    void prepare (double sampleRate, const EnvelopeShape& shape, const ActivityTuning& activity, int alignSamples = -1);
    void reset();
    int latency() const noexcept;
    /** in and out may be the same buffer. */
    void process (const float* demandDb, float* grDb, int numSamples) noexcept;

private:
    friend class EnvelopeBank;

    /** The one place where samples are processed, for a single envelope and for a bank alike.
        Runs `count` envelopes on the same demand; envelope k writes to rows + k * stride. */
    static void run (LookaheadEnvelope* envelopes, int count, const float* demandDb,
                     float* rows, std::ptrdiff_t stride, int numSamples) noexcept;

    SlidingMax hold_;               ///< step 1: largest demand of the last 2W+1 samples
    HannSmoother attack_;           ///< step 4: Hann-weighted mean of the last 2W+1 released values
    DelayLine align_;               ///< step 5: pads the latency from 2W up to the requested alignment

    // The activity follower and the release run in double precision. The slow release only applies
    // while the activity is within about 1e-4 of 1, and the release factor itself is that close to 1.
    // Single precision resolves neither: the follower stalls short of 1 and the release comes out
    // several times faster than the tuned time at high sample rates.
    double riseCoeff_ = 1.0;        ///< activity follower, step towards 1 per sample
    double fallCoeff_ = 1.0;        ///< activity follower, step towards 0 per sample
    double releaseFast_ = 0.0;      ///< cFast: factor per sample at activity 0
    double releaseSpan_ = 0.0;      ///< cSlow - cFast
    float activityFloorDb_ = 0.0f;

    double activity_ = 0.0;         ///< a[n-1]
    double released_ = 0.0;         ///< y[n-1]
    int latency_ = 0;
};

/** The graded family of envelopes. Candidate 0 is the fastest, count-1 the slowest. */
struct SpeedFamilyTuning
{
    int count = 8;                  ///< number of candidates K (2..16)
    float holdMinSec = 0.00003f;    ///< hold half-window of candidate 1 (candidate 0 always has none)
    float holdMaxSec = 0.004f;      ///< hold half-window of candidate K-1
    float releaseFastMinSec = 0.0f; ///< fast release of candidate 1 (candidate 0: instant)
    float releaseFastMaxSec = 0.01f;///< fast release of candidate K-1
    float releaseSlowMinSec = 0.02f;///< slow release of candidate 0
    float releaseSlowMaxSec = 0.12f;///< slow release of candidate K-1
    ActivityTuning activity;

    /** Shape of candidate k: geometric spacing between the minimum and maximum of each time. */
    EnvelopeShape shapeOf (int k) const noexcept;

    template <class V> void visit (V&& v)
    {
        v ("count", count); v ("holdMinSec", holdMinSec); v ("holdMaxSec", holdMaxSec);
        v ("releaseFastMinSec", releaseFastMinSec); v ("releaseFastMaxSec", releaseFastMaxSec);
        v ("releaseSlowMinSec", releaseSlowMinSec); v ("releaseSlowMaxSec", releaseSlowMaxSec);
        v.group ("activity", activity);
    }
};

/** K time-aligned candidates on one demand signal, plus the per-sample blend. */
class EnvelopeBank
{
public:
    void prepare (double sampleRate, const SpeedFamilyTuning& family, int maxBlockSize);
    void reset();
    int count() const noexcept;
    /** Common latency of every candidate: 2*round(holdMaxSec*fs). */
    int latency() const noexcept;
    /** Runs every candidate on the same demand. Results stay valid until the next call. numSamples <= maxBlockSize. */
    void process (const float* demandDb, int numSamples) noexcept;
    /** Candidate k's gain reduction (dB) for the block just processed. */
    const float* candidate (int k) const noexcept;
    /** grDb[n] = c[i][n] + (c[i+1][n] - c[i][n]) * (f - i), f = clamp(index[n], 0, K-1), i = min(floor(f), K-2). */
    void blend (const float* index, float* grDb, int numSamples) const noexcept;

private:
    std::vector<LookaheadEnvelope> env_;
    std::vector<float> out_;        ///< one row of maxBlock_ samples per candidate; candidate k starts at k * maxBlock_
    int maxBlock_ = 0;
    int latency_ = 0;
};

} // namespace lufsmaxx
