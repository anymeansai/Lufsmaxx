// Soft clipper: a memoryless curve applied at four times the sample rate, with a mix control.
//
// A curve that bends the waveform creates harmonics. Applied at the base rate, the ones above half
// the sample rate would fold back as inharmonic tones. So the signal is first brought to the 4x rate,
// bent there, and brought back: the half-band filters on the way down remove most of what would fold.
//
// Per block and channel:
//   1. Up to the 4x rate (Oversampler4x, whole blocks).
//   2. At the 4x rate, sample by sample: out = mix * shape (u) + (1 - mix) * u. Mix, drive and knee
//      start glide toward what the settings ask for, one step per 4x-rate sample.
//   3. Back down to the base rate.
//   4. The input also goes through a plain delay of the same length. That clean copy is the output
//      while the stage is off, and the other end of the crossfade when it is switched.
//
// Everything that changes over time (switch, crossfade, glide) is counted in samples and never looks
// at where a block starts or ends, so any split of the input gives the same output.

#include "lufsmaxx/SoftClip.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace lufsmaxx {

namespace {

constexpr int kNumShapes = static_cast<int> (std::size (SoftClipTuning{}.drive));
constexpr int kOversampling = 4;        // what Oversampler4x does
constexpr float kCeiling = 1.0f;        // unity-ceiling domain: the curve tops out here
constexpr float kKneeEnd = 2.0f;        // the knee polynomial is defined on t in [0, kKneeEnd]

// The audio is float. A setting this close to its target changes a full-scale sample by far less
// than float resolution, so the glide may stop there. That makes "arrived" an exact state, which
// is what lets the steady case run without the glide.
constexpr double kSettledWithin = 1e-9;

/** One curve of the family, with everything a sample needs worked out once. */
struct Curve
{
    float drive;
    float kneeStart;    // v0: linear below
    float kneeWidth;    // k = ceiling - v0; the knee covers kKneeEnd times this
    float invWidth;     // 1 / k (0 when there is no knee)
    float flatFrom;     // v0 + kKneeEnd * k: at the ceiling from here on
};

inline Curve makeCurve (float drive, float kneeStart) noexcept
{
    Curve c;
    c.drive = drive;
    c.kneeStart = kneeStart;
    c.kneeWidth = kCeiling - kneeStart;
    c.invWidth = c.kneeWidth > 0.0f ? 1.0f / c.kneeWidth : 0.0f;
    c.flatFrom = kneeStart + kKneeEnd * c.kneeWidth;
    return c;
}

// Tuning values are used as they are inside their meaningful range. Outside it (or not a number)
// they are read as the nearest value that still gives a curve: no drive, or no knee at all.
float limitDrive (float drive) noexcept { return drive > 0.0f ? drive : 0.0f; }
float limitKneeStart (float v0) noexcept { return v0 > 0.0f ? std::min (v0, kCeiling) : 0.0f; }
float limitMix (float mix) noexcept { return mix > 0.0f ? std::min (mix, 1.0f) : 0.0f; }

int limitShape (int shape) noexcept { return std::clamp (shape, 0, kNumShapes - 1); }

/** Number of polynomial terms up to the last non-zero coefficient. Leaving out trailing zeros does
    not change the value: they only add 0 at the start of the evaluation below. */
int polyOrderOf (const SoftClipTuning& t) noexcept
{
    int order = static_cast<int> (std::size (t.kneePoly));

    while (order > 0 && t.kneePoly[order - 1] == 0.0f)
        --order;

    return order;
}

/** The wet curve for one sample. Both shape() and process() go through here, so the processor at
    the 4x rate is the published static curve, bit for bit. */
inline float shapeSample (float x, const Curve& c, const float* poly, int order) noexcept
{
    const float v = std::abs (x) * c.drive;
    float f;

    if (v <= c.kneeStart)
    {
        f = v;                          // linear part; kneeStart <= ceiling, so this is in range
    }
    else if (! (v < c.flatFrom))        // also taken when v is not a number
    {
        f = kCeiling;
    }
    else
    {
        // p (t) = c1 t + c2 t^2 + ... = t (c1 + t (c2 + ...)), from the highest term inward.
        const float t = (v - c.kneeStart) * c.invWidth;
        float p = 0.0f;

        for (int i = order; i-- > 0;)
            p = (p + poly[i]) * t;

        f = c.kneeStart + c.kneeWidth * p;

        if (! (f < kCeiling))           // a fitted polynomial may overshoot by a rounding error or more
            f = kCeiling;
    }

    return std::copysign (f, x);
}

/** mix = 1 gives exactly the wet sample and mix = 0 exactly the dry one. */
inline float mixSample (float u, float mix, float dry, const Curve& c, const float* poly, int order) noexcept
{
    return mix * shapeSample (u, c, poly, order) + dry * u;
}

inline void glideStep (double& value, double target, double coeff) noexcept
{
    if (value == target)
        return;

    value += coeff * (target - value);

    if (std::abs (target - value) < kSettledWithin)
        value = target;
}

int secondsToSamples (float seconds, double sampleRate) noexcept
{
    return seconds > 0.0f && sampleRate > 0.0 ? roundToInt (static_cast<double> (seconds) * sampleRate) : 0;
}

} // namespace

//======================================================================================================

void SoftClip::prepare (double sampleRate, int numChannels, int maxBlockSize, const SoftClipTuning& tuning)
{
    tuning_ = tuning;
    numCh_ = std::clamp (numChannels, 0, kMaxChannels);
    maxBlock_ = std::max (1, maxBlockSize);
    polyOrder_ = polyOrderOf (tuning_);

    // The first one is always built: it is also where the latency comes from.
    for (int ch = 0; ch < std::max (1, numCh_); ++ch)
        oversampler_[ch].prepare (tuning.halfbandTaps1, tuning.halfbandTaps2, static_cast<double> (tuning.halfbandAttenDb), maxBlock_);

    latency_ = oversampler_[0].latency();

    for (int ch = 0; ch < kMaxChannels; ++ch)
        delay_[ch].prepare (ch < numCh_ ? latency_ : 0);

    // Up and down together are one symmetric FIR filter. Its delay is half its length, so after
    // twice the latency nothing from before a reset is left in any of its sums.
    warmLength_ = 2 * latency_;

    // A crossfade of less than one sample is a switch on the next sample.
    fadeLength_ = std::max (1, secondsToSamples (tuning.switchFadeSec, sampleRate));
    glideCoeff_ = static_cast<double> (onePoleCoeff (static_cast<double> (tuning.paramSmoothSec), kOversampling * sampleRate));

    up_.assign (static_cast<size_t> (kOversampling * maxBlock_), 0.0f);
    wet_.assign (static_cast<size_t> (maxBlock_), 0.0f);
    weight_.assign (static_cast<size_t> (maxBlock_), 0.0f);

    updateTargets();    // the same settings may mean other values under the new tuning
    reset();
}

void SoftClip::reset()
{
    for (auto& o : oversampler_)
        o.reset();

    for (auto& d : delay_)
        d.reset();

    // The switch and the glide are taken from the settings when the first sample arrives.
    primed_ = false;
    running_ = false;
    warm_ = 0;
    fadePos_ = 0;
    current_ = target_;
}

int SoftClip::latency() const noexcept { return latency_; }

void SoftClip::setParams (bool on, float mix, int shape) noexcept
{
    on_ = on;
    mix_ = limitMix (mix);
    shape_ = limitShape (shape);
    updateTargets();
}

void SoftClip::updateTargets() noexcept
{
    target_.mix = static_cast<double> (mix_);
    target_.drive = static_cast<double> (limitDrive (tuning_.drive[shape_]));
    target_.kneeStart = static_cast<double> (limitKneeStart (tuning_.kneeStart[shape_]));
}

float SoftClip::shape (float x, int s, const SoftClipTuning& tuning) noexcept
{
    const int index = limitShape (s);
    const Curve curve = makeCurve (limitDrive (tuning.drive[index]), limitKneeStart (tuning.kneeStart[index]));
    return shapeSample (x, curve, tuning.kneePoly, polyOrderOf (tuning));
}

//======================================================================================================

void SoftClip::process (float* const* io, int numSamples) noexcept
{
    if (numSamples <= 0 || numCh_ <= 0 || maxBlock_ <= 0)
        return;

    if (! primed_)
    {
        // The filters are clear (prepare() or reset() came just before), which is the right past
        // for a stream that starts here, so there is nothing to warm up.
        primed_ = true;
        running_ = on_;
        warm_ = 0;
        fadePos_ = on_ ? fadeLength_ : 0;
        current_ = target_;
    }

    // The scratch buffers hold maxBlock_ samples; longer calls go through in pieces.
    for (int offset = 0; offset < numSamples; offset += maxBlock_)
        processChunk (io, offset, std::min (maxBlock_, numSamples - offset));
}

void SoftClip::processChunk (float* const* io, int offset, int n) noexcept
{
    // --- The switch ---------------------------------------------------------------------------------
    // Settings only change between calls, so within a chunk the switch moves in one direction. This
    // part works out how many leading samples need the processed path and with what weight.
    int wetCount = 0;
    bool allWet = false;        // every sample of the chunk is the processed signal alone

    if (on_)
    {
        if (! running_)
        {
            // Coming from fully off: the filters hold a stretch of signal from before the stage
            // went off. Clear them, and take the settings as they are now; nobody heard the glide
            // stand still.
            for (int ch = 0; ch < numCh_; ++ch)
                oversampler_[ch].reset();

            current_ = target_;
            running_ = true;
            warm_ = warmLength_;
        }

        wetCount = n;
        allWet = (warm_ == 0 && fadePos_ == fadeLength_);

        if (! allWet)
        {
            const float length = static_cast<float> (fadeLength_);

            for (int j = 0; j < n; ++j)
            {
                // Counting whole steps makes both ends exact: 0 / N is 0 and N / N is 1.
                if (warm_ > 0)
                    --warm_;
                else if (fadePos_ < fadeLength_)
                    ++fadePos_;

                weight_[static_cast<size_t> (j)] = static_cast<float> (fadePos_) / length;
            }
        }
    }
    else if (running_)
    {
        // Fading out (or giving up a warm-up, where the position is still 0). The sample on which
        // the weight reaches 0 is already clean, so the processed path stops one sample earlier.
        const float length = static_cast<float> (fadeLength_);
        wetCount = std::clamp (fadePos_ - 1, 0, n);

        for (int j = 0; j < wetCount; ++j)
            weight_[static_cast<size_t> (j)] = static_cast<float> (fadePos_ - 1 - j) / length;

        fadePos_ = std::max (0, fadePos_ - n);
        warm_ = 0;
        running_ = fadePos_ > 0;
    }

    // --- The audio ----------------------------------------------------------------------------------
    Glide glideEnd = current_;

    for (int ch = 0; ch < numCh_; ++ch)
    {
        float* x = io[ch] + offset;

        if (wetCount > 0)
        {
            oversampler_[ch].upsample (x, up_.data(), wetCount);

            // Every channel takes the same glide, so each one starts it from the same place.
            glideEnd = current_;
            shapeBlock (up_.data(), kOversampling * wetCount, glideEnd);
        }

        // In place: from here on x is the clean signal, late by the latency. It is fed on every
        // sample, also while only the processed signal is heard, so it is ready for a switch.
        delay_[ch].process (x, x, n);

        if (allWet)
        {
            oversampler_[ch].downsample (up_.data(), x, n);
        }
        else if (wetCount > 0)
        {
            oversampler_[ch].downsample (up_.data(), wet_.data(), wetCount);

            for (int j = 0; j < wetCount; ++j)
            {
                const float w = weight_[static_cast<size_t> (j)];
                const float processed = wet_[static_cast<size_t> (j)];

                // The two ends are copies, not sums: a sample at full weight must not depend on
                // whether its chunk also held part of a fade.
                if (w >= 1.0f)
                    x[j] = processed;
                else if (w > 0.0f)
                    x[j] = x[j] + w * (processed - x[j]);
            }
        }
    }

    current_ = glideEnd;
}

void SoftClip::shapeBlock (float* u, int count, Glide& glide) const noexcept
{
    const float* poly = tuning_.kneePoly;
    const int order = polyOrder_;

    if (glide.mix == target_.mix && glide.drive == target_.drive && glide.kneeStart == target_.kneeStart)
    {
        // Nothing is moving: one curve and one mix for the whole run.
        const float mix = static_cast<float> (glide.mix);
        const float dry = 1.0f - mix;
        const Curve curve = makeCurve (static_cast<float> (glide.drive), static_cast<float> (glide.kneeStart));

        for (int i = 0; i < count; ++i)
            u[i] = mixSample (u[i], mix, dry, curve, poly, order);

        return;
    }

    // A setting changed a moment ago: a new curve and mix for every sample. Once all three have
    // arrived this computes exactly what the loop above does, from the same values.
    const double coeff = glideCoeff_;
    double mixNow = glide.mix;
    double driveNow = glide.drive;
    double kneeNow = glide.kneeStart;

    for (int i = 0; i < count; ++i)
    {
        glideStep (mixNow, target_.mix, coeff);
        glideStep (driveNow, target_.drive, coeff);
        glideStep (kneeNow, target_.kneeStart, coeff);

        const float mix = static_cast<float> (mixNow);
        const Curve curve = makeCurve (static_cast<float> (driveNow), static_cast<float> (kneeNow));
        u[i] = mixSample (u[i], mix, 1.0f - mix, curve, poly, order);
    }

    glide.mix = mixNow;
    glide.drive = driveNow;
    glide.kneeStart = kneeNow;
}

} // namespace lufsmaxx
