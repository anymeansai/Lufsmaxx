#include "lufsmaxx/CatchLimiter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

#include "lufsmaxx/util/Math.h"
#include "lufsmaxx/util/Window.h"

namespace lufsmaxx {

namespace {

/** The engine works in the unity-ceiling domain (docs/DESIGN.md): the ceiling is always 1.0. */
constexpr float kCeiling = 1.0f;

/** Interpolation factors the detector accepts. Anything else is taken to the nearest of them. */
constexpr int kMinOversample = 2;
constexpr int kMidOversample = 4;
constexpr int kMaxOversample = 8;

/** Lanes of one coefficient row: at least kMaxOversample - 1 phases, padded to a vector-friendly width. */
constexpr int kLanes = 8;
static_assert (kLanes >= kMaxOversample - 1);

/** Limits of tapsPerPhase. The count must be even, so that the filter's delay is a whole number of
    input samples; the upper limit only keeps a nonsense tuning file from building a huge filter. */
constexpr int kMinTapsPerPhase = 2;
constexpr int kMaxTapsPerPhase = 64;

/** Cut-off of the interpolation filter: the Nyquist frequency of the input, in cycles per input sample. */
constexpr double kInputNyquist = 0.5;

int usableOversample (int requested) noexcept
{
    if (requested <= (kMinOversample + kMidOversample) / 2)
        return kMinOversample;

    return requested <= (kMidOversample + kMaxOversample) / 2 ? kMidOversample : kMaxOversample;
}

int usableTapsPerPhase (int requested) noexcept
{
    const int taps = std::clamp (requested, kMinTapsPerPhase, kMaxTapsPerPhase);
    return taps + (taps & 1);
}

/** Peak in dB of reduction needed to bring it to the ceiling, plus a margin. A peak that is not a
    finite number is treated as the largest finite one: the envelope ignores a demand that is not
    finite, and such a peak needs all the reduction there is, not none. */
float demandDb (float peak, float marginDb) noexcept
{
    constexpr float largest = std::numeric_limits<float>::max();
    const float p = peak <= largest ? peak : largest;
    const float db = linToDb (p / kCeiling) + marginDb;
    return db > 0.0f ? db : 0.0f;
}

/** Hard clip at the ceiling. A value that is not a number becomes silence rather than reaching the output. */
float clipToCeiling (float v) noexcept
{
    if (v >= -kCeiling && v <= kCeiling)
        return v;

    return v > 0.0f ? kCeiling : (v < 0.0f ? -kCeiling : 0.0f);
}

} // namespace

//======================================================================================================
// TruePeakDetector

void TruePeakDetector::prepare (double /*sampleRate*/, const TruePeakTuning& tuning)
{
    // The filter works in input samples, so it is the same at every sample rate.
    const int oversample = usableOversample (tuning.oversample);
    taps_ = usableTapsPerPhase (tuning.tapsPerPhase);
    phases_ = oversample - 1;
    span_ = taps_ + 1;
    latency_ = taps_ / 2;

    // Prototype: oversample * taps + 1 taps, odd, so its delay is taps/2 input samples exactly. The gain
    // of `oversample` makes up for the zeros a zero-stuffed input would have between its samples.
    const int length = oversample * taps_ + 1;
    std::vector<float> prototype (static_cast<std::size_t> (length));
    designLowpassKaiser (prototype.data(), length, kInputNyquist / oversample,
                         static_cast<double> (tuning.kaiserBeta), static_cast<double> (oversample));

    // The point p/oversample of the way from x[n-L-1] to x[n-L] is sum_j h[O*j + p] * x[n-1-j],
    // j = 0 .. taps-1. Stored oldest sample first: tap i meets x[n-taps+i], which is j = taps-1-i.
    coeffs_.assign (static_cast<std::size_t> (kLanes) * static_cast<std::size_t> (taps_), 0.0f);
    for (int p = 1; p <= phases_; ++p)
        for (int i = 0; i < taps_; ++i)
            coeffs_[static_cast<std::size_t> (i * kLanes + p - 1)] = prototype[static_cast<std::size_t> (oversample * (taps_ - 1 - i) + p)];

    history_.assign (2 * static_cast<std::size_t> (span_), 0.0f);
    reset();
}

void TruePeakDetector::reset()
{
    std::fill (history_.begin(), history_.end(), 0.0f);
    pos_ = 0;
}

int TruePeakDetector::latency() const noexcept
{
    return latency_;
}

void TruePeakDetector::process (const float* x, float* peakOut, int numSamples) noexcept
{
    if (span_ == 0)
    {
        // Not prepared: no filter, so the sample peak is the best estimate there is.
        for (int i = 0; i < numSamples; ++i)
            peakOut[i] = std::abs (x[i]);

        return;
    }

    float* const history = history_.data();
    const float* const coeffs = coeffs_.data();
    const int newest = span_ - 1;
    int pos = pos_;

    for (int i = 0; i < numSamples; ++i)
    {
        // Each input goes in twice, span_ apart, so the last span_ inputs always sit in one run
        // starting at pos + 1, oldest first: window[0] = x[n-taps] .. window[taps] = x[n].
        const float v = x[i];
        history[pos] = v;
        history[pos + span_] = v;
        const float* const window = history + pos + 1;

        // The sample itself is taken as it is, not through the filter, so the estimate is never
        // below it whatever the filter's ripple does.
        float peak = std::abs (window[newest - latency_]);

        // Every lane sums its own point; unused lanes stay at zero. Even and odd taps go to separate
        // sums (taps_ is even), which halves the chain of dependent additions and keeps the loop in a
        // form compilers vectorise at every optimisation level.
        float even[kLanes] = {};
        float odd[kLanes] = {};
        for (int j = 0; j < taps_; j += 2)
        {
            const float* const c = coeffs + j * kLanes;
            const float w0 = window[j];
            const float w1 = window[j + 1];
            for (int p = 0; p < kLanes; ++p)
            {
                even[p] += c[p] * w0;
                odd[p] += c[kLanes + p] * w1;
            }
        }

        for (int p = 0; p < phases_; ++p)
            peak = std::max (peak, std::abs (even[p] + odd[p]));

        peakOut[i] = peak;

        if (++pos == span_)
            pos = 0;
    }

    pos_ = pos;
}

//======================================================================================================
// CatchLimiter

void CatchLimiter::prepare (double sampleRate, int numChannels, int maxBlockSize, const CatchTuning& tuning)
{
    numChannels_ = std::clamp (numChannels, 1, kMaxChannels);
    maxBlock_ = std::max (1, maxBlockSize);
    marginDb_ = tuning.truePeakMarginDb;

    envelope_.prepare (sampleRate, tuning.shape, tuning.activity);

    // Every channel gets a detector, even with True Peak off: the audio is delayed by its latency
    // either way, so switching never moves the output in time.
    int detectorLatency = 0;
    for (Channel& c : channels_)
    {
        c.truePeak.prepare (sampleRate, tuning.truePeak);
        detectorLatency = c.truePeak.latency();
        c.peakAlign.prepare (detectorLatency);
        c.audio.prepare (envelope_.latency());
    }

    latency_ = detectorLatency + envelope_.latency();

    // Rows of maxBlock_: true peak and aligned audio per channel, then the demand.
    scratch_.assign (static_cast<std::size_t> (2 * kMaxChannels + 1) * static_cast<std::size_t> (maxBlock_), 0.0f);

    reset();
}

void CatchLimiter::reset()
{
    for (Channel& c : channels_)
    {
        c.truePeak.reset();
        c.peakAlign.reset();
        c.audio.reset();
    }

    envelope_.reset();
    lastGr_ = 0.0f;
}

int CatchLimiter::latency() const noexcept
{
    return latency_;
}

void CatchLimiter::setTruePeak (bool on) noexcept
{
    truePeakOn_ = on;
}

float CatchLimiter::lastReductionDb() const noexcept
{
    return lastGr_;
}

void CatchLimiter::process (float* const* io, int numSamples) noexcept
{
    float largest = 0.0f;

    // An unprepared limiter has no buffers (maxBlock_ = 0) and leaves the audio alone.
    if (maxBlock_ > 0)
    {
        for (int done = 0; done < numSamples;)
        {
            const int n = std::min (maxBlock_, numSamples - done);
            largest = std::max (largest, processChunk (io, done, n));
            done += n;
        }
    }

    lastGr_ = largest;
}

float CatchLimiter::processChunk (float* const* io, int offset, int numSamples) noexcept
{
    const std::ptrdiff_t stride = maxBlock_;
    float* const truePeakRows = scratch_.data();
    float* const alignedRows = truePeakRows + kMaxChannels * stride;
    float* const demand = alignedRows + kMaxChannels * stride;

    for (int ch = 0; ch < numChannels_; ++ch)
    {
        Channel& c = channels_[ch];
        const float* const in = io[ch] + offset;
        c.truePeak.process (in, truePeakRows + ch * stride, numSamples);
        c.peakAlign.process (in, alignedRows + ch * stride, numSamples);
    }

    // One demand for all channels: the loudest one sets the gain of every channel.
    const bool truePeak = truePeakOn_;
    const float marginDb = truePeak ? marginDb_ : 0.0f;
    for (int i = 0; i < numSamples; ++i)
    {
        float peak = 0.0f;
        for (int ch = 0; ch < numChannels_; ++ch)
        {
            const float v = truePeak ? truePeakRows[ch * stride + i] : std::abs (alignedRows[ch * stride + i]);
            peak = std::max (peak, v);
        }

        demand[i] = demandDb (peak, marginDb);
    }

    // The envelope turns the demand into gain reduction in place, and the row then becomes the
    // linear gain. Exactly 0 dB is exactly 1, which leaves material below the ceiling untouched.
    envelope_.process (demand, demand, numSamples);

    float largest = 0.0f;
    for (int i = 0; i < numSamples; ++i)
    {
        const float g = demand[i];
        largest = std::max (largest, g);
        demand[i] = g > 0.0f ? dbToLin (-g) : 1.0f;
    }

    for (int ch = 0; ch < numChannels_; ++ch)
    {
        float* const aligned = alignedRows + ch * stride;
        float* const out = io[ch] + offset;
        channels_[ch].audio.process (aligned, aligned, numSamples);

        for (int i = 0; i < numSamples; ++i)
        {
            const float gain = demand[i];
            const float v = aligned[i];
            out[i] = clipToCeiling (gain < 1.0f ? v * gain : v);
        }
    }

    return largest;
}

} // namespace lufsmaxx
