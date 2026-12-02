#include "lufsmaxx/Envelope.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <limits>

namespace lufsmaxx {

namespace {

/** States smaller than this become exact zero, so a decaying tail ends instead of lingering as denormals. */
constexpr double kFlushBelow = 1.0e-30;

/** Limits of SpeedFamilyTuning::count. */
constexpr int kMinCandidates = 2;
constexpr int kMaxCandidates = 16;

/** Longest half-window accepted, in samples. Far beyond any useful hold: it only keeps the window
    arithmetic inside int and the buffers of a sane size if a tuning file holds nonsense. */
constexpr double kMaxHoldSamples = 1048576.0;

double usableRate (double sampleRate) noexcept
{
    return sampleRate > 0.0 ? sampleRate : 0.0;
}

/** W = round(holdSec * fs), never negative. */
int holdSamples (double holdSec, double sampleRate) noexcept
{
    const double samples = holdSec * sampleRate;
    return samples > 0.0 ? roundToInt (std::min (samples, kMaxHoldSamples)) : 0;
}

/** Factor per sample of an exponential release with time constant tau. tau <= 0: 0, an instant release. */
double releaseFactor (double tauSeconds, double sampleRate) noexcept
{
    const double tauSamples = tauSeconds * sampleRate;
    return tauSamples > 0.0 ? std::exp (-1.0 / tauSamples) : 0.0;
}

float notNegative (float v) noexcept
{
    return v > 0.0f ? v : 0.0f;
}

/** The value a fraction t (0..1) of the way from lo to hi.
    Steps have equal ratios when both ends are positive. A zero end has no ratio to anything, so the
    steps have equal differences instead. Both ends are returned exactly. */
float graded (float lo, float hi, double t) noexcept
{
    if (t <= 0.0)
        return lo;

    if (t >= 1.0)
        return hi;

    const double a = static_cast<double> (lo);
    const double b = static_cast<double> (hi);
    const double v = (a > 0.0 && b > 0.0) ? a * std::pow (b / a, t) : a + (b - a) * t;

    return std::clamp (static_cast<float> (v), std::min (lo, hi), std::max (lo, hi));
}

} // namespace

//======================================================================================================
// LookaheadEnvelope

void LookaheadEnvelope::prepare (double sampleRate, const EnvelopeShape& shape, const ActivityTuning& activity, int alignSamples)
{
    const double fs = usableRate (sampleRate);
    const int halfWindow = holdSamples (static_cast<double> (shape.holdSec), fs);
    const int window = 2 * halfWindow + 1;
    const int ownLatency = 2 * halfWindow;

    // The envelope cannot answer earlier than its own look-ahead, so a shorter alignment (or none,
    // which is negative) gives the look-ahead itself rather than a broken guarantee.
    latency_ = std::max (alignSamples, ownLatency);

    hold_.prepare (window);
    attack_.prepare (window);
    align_.prepare (latency_ - ownLatency);

    activityFloorDb_ = activity.floorDb;
    riseCoeff_ = static_cast<double> (onePoleCoeff (static_cast<double> (activity.riseSec), fs));
    fallCoeff_ = static_cast<double> (onePoleCoeff (static_cast<double> (activity.fallSec), fs));
    releaseFast_ = releaseFactor (static_cast<double> (shape.releaseFastSec), fs);
    releaseSpan_ = releaseFactor (static_cast<double> (shape.releaseSlowSec), fs) - releaseFast_;

    reset();
}

void LookaheadEnvelope::reset()
{
    hold_.reset();
    attack_.reset();
    align_.reset();
    activity_ = 0.0;
    released_ = 0.0;
}

int LookaheadEnvelope::latency() const noexcept
{
    return latency_;
}

void LookaheadEnvelope::process (const float* demandDb, float* grDb, int numSamples) noexcept
{
    run (this, 1, demandDb, grDb, 0, numSamples);
}

void LookaheadEnvelope::run (LookaheadEnvelope* envelopes, int count, const float* demandDb,
                             float* rows, std::ptrdiff_t stride, int numSamples) noexcept
{
    const float largest = std::numeric_limits<float>::max();

    // Sample by sample, every stage of every envelope in turn. The stages of one envelope and the
    // envelopes of a bank are separate chains of arithmetic, each waiting only for its own previous
    // result, so the processor works on all of them at once. Stage after stage over the whole block
    // would make it wait for one chain at a time. The result does not depend on the block size either
    // way: each stage only ever sees its own stream of samples.
    for (int i = 0; i < numSamples; ++i)
    {
        // Read before anything is written: a single envelope may work in place.
        // A demand that is infinite or not a number cannot be met. Inside the hold it would hide the
        // real demands next to it for a whole window, and inside the release it would stay for good,
        // so it counts as no demand before it gets anywhere.
        const float raw = demandDb[i];
        const float demand = (raw >= -largest && raw <= largest) ? raw : 0.0f;

        for (int k = 0; k < count; ++k)
        {
            LookaheadEnvelope& e = envelopes[k];

            // Hold. Why the latency is 2W: the smoothed value at time n averages the held values of
            // times n-2W..n, and every one of those windows reaches back at least to n-2W. Each
            // averaged value is therefore at least d[n-2W], and so is their weighted mean.
            const float h = e.hold_.push (demand);

            // Activity.
            const bool active = h > e.activityFloorDb_;
            double a = e.activity_;
            a += (active ? e.riseCoeff_ : e.fallCoeff_) * ((active ? 1.0 : 0.0) - a);
            a = a < kFlushBelow ? 0.0 : a;
            e.activity_ = a;

            // Release. The factor stays within 0..1, so the value never grows by itself, and it starts
            // at zero, so it never goes negative whatever the demand does.
            const double decayed = (e.releaseFast_ + a * e.releaseSpan_) * e.released_;
            const double held = static_cast<double> (h);
            double y = held > decayed ? held : decayed;
            y = y < kFlushBelow ? 0.0 : y;
            e.released_ = y;

            // Attack. The hold kept every peak for 2W+1 samples, exactly the span of the Hann window,
            // so the mean arrives at the full peak value when the window is filled with it.
            const float smoothed = e.attack_.push (static_cast<float> (y));

            rows[static_cast<std::ptrdiff_t> (k) * stride + i] = e.align_.push (smoothed);
        }
    }
}

//======================================================================================================
// SpeedFamilyTuning

EnvelopeShape SpeedFamilyTuning::shapeOf (int k) const noexcept
{
    const int last = std::clamp (count, kMinCandidates, kMaxCandidates) - 1;
    const int index = std::clamp (k, 0, last);

    EnvelopeShape shape;

    // The slow release is graded over the whole family, candidate 0 included.
    shape.releaseSlowSec = graded (notNegative (releaseSlowMinSec), notNegative (releaseSlowMaxSec),
                                   static_cast<double> (index) / static_cast<double> (last));

    if (index == 0)
    {
        shape.holdSec = 0.0f;
        shape.releaseFastSec = 0.0f;
        return shape;
    }

    // Hold and fast release are graded over candidates 1..last. A family of two has only one of
    // those, and it is the slow end.
    const double t = last > 1 ? static_cast<double> (index - 1) / static_cast<double> (last - 1) : 1.0;

    // No candidate may look further ahead than the slowest one: the bank's latency is fixed by holdMaxSec.
    const float holdMax = notNegative (holdMaxSec);
    shape.holdSec = graded (std::min (notNegative (holdMinSec), holdMax), holdMax, t);
    shape.releaseFastSec = graded (notNegative (releaseFastMinSec), notNegative (releaseFastMaxSec), t);

    return shape;
}

//======================================================================================================
// EnvelopeBank

void EnvelopeBank::prepare (double sampleRate, const SpeedFamilyTuning& family, int maxBlockSize)
{
    const int numCandidates = std::clamp (family.count, kMinCandidates, kMaxCandidates);

    latency_ = 2 * holdSamples (static_cast<double> (notNegative (family.holdMaxSec)), usableRate (sampleRate));
    maxBlock_ = std::max (0, maxBlockSize);

    env_.assign (static_cast<std::size_t> (numCandidates), LookaheadEnvelope {});

    for (int k = 0; k < numCandidates; ++k)
    {
        EnvelopeShape shape = family.shapeOf (k);

        // Candidate 0 is the demand itself, only delayed (docs/DESIGN.md). With any slow release left
        // in, sustained limiting would stretch its tails and it would stop being that. Its slow
        // release time is where the family's spacing starts, not a time it applies.
        if (k == 0)
            shape.releaseSlowSec = 0.0f;

        env_[static_cast<std::size_t> (k)].prepare (sampleRate, shape, family.activity, latency_);
    }

    out_.assign (static_cast<std::size_t> (numCandidates) * static_cast<std::size_t> (maxBlock_), 0.0f);
}

void EnvelopeBank::reset()
{
    for (auto& e : env_)
        e.reset();

    std::fill (out_.begin(), out_.end(), 0.0f);
}

int EnvelopeBank::count() const noexcept
{
    return static_cast<int> (env_.size());
}

int EnvelopeBank::latency() const noexcept
{
    return latency_;
}

void EnvelopeBank::process (const float* demandDb, int numSamples) noexcept
{
    assert (numSamples <= maxBlock_);

    LookaheadEnvelope::run (env_.data(), count(), demandDb, out_.data(), maxBlock_, std::min (numSamples, maxBlock_));
}

const float* EnvelopeBank::candidate (int k) const noexcept
{
    assert (k >= 0 && k < count());
    const int index = std::clamp (k, 0, std::max (0, count() - 1));

    return out_.data() + static_cast<std::ptrdiff_t> (index) * maxBlock_;
}

void EnvelopeBank::blend (const float* index, float* grDb, int numSamples) const noexcept
{
    assert (numSamples <= maxBlock_);

    // An unprepared bank has no rows and maxBlock_ = 0, so nothing below runs for it.
    const int n = std::min (numSamples, maxBlock_);
    const int lastPair = count() - 2;
    const float top = static_cast<float> (count() - 1);
    const float* const rows = out_.data();
    const std::ptrdiff_t stride = maxBlock_;

    for (int i = 0; i < n; ++i)
    {
        // Written so that an index that is not a number lands on candidate 0 instead of reaching the
        // integer conversion.
        float f = index[i];
        f = f > 0.0f ? f : 0.0f;
        f = f < top ? f : top;

        const int lower = std::min (static_cast<int> (f), lastPair);
        const float frac = f - static_cast<float> (lower);

        const float* const p = rows + static_cast<std::ptrdiff_t> (lower) * stride + i;
        const float lo = p[0];
        const float hi = p[stride];

        // lo + (hi - lo) does not always round back to hi, so the top of the range is taken directly.
        // Rounding can also leave the result a step outside its two neighbours; keeping it between
        // them means a blend never covers less than both candidates do.
        const float mixed = frac < 1.0f ? lo + (hi - lo) * frac : hi;
        grDb[i] = std::clamp (mixed, std::min (lo, hi), std::max (lo, hi));
    }
}

} // namespace lufsmaxx
