// BandAllocator, TransientDetector and StereoLinker: the three small pieces that turn the band
// samples of the multiband stage into one demand (dB of reduction) per band and channel.
//
// BandAllocator. The bands of a channel are summed after their gains, so the ceiling applies to the
// signed sum, not to each band. Per sample:
//   1. If the sum is inside the ceiling nothing is reduced.
//   2. Otherwise only the bands that push in the direction of the overshoot can help. Bands of the
//      opposite sign pull the sum back, so they are left alone and their magnitude is added to what
//      the pushing bands may use: budget = ceiling + sum of opposing magnitudes.
//   3. The pushing bands share the budget by weighted water-filling: a common level is raised until
//      the budget is used up. A band below its share (weight x level) keeps its sample, and what it
//      leaves unused goes to the others; the rest are brought down to exactly their share.
//      The reduced sum then sits exactly on the ceiling, so no band loses more than it must.
//
// TransientDetector. A fast and a slow follower of the summed channel magnitudes. Their ratio is
// near 1 for steady programme and jumps when the level rises faster than the slow follower can.
//
// StereoLinker. Pulls every channel's demand toward the largest one, so a peak in one channel does
// not shift the stereo image.

#include "lufsmaxx/BandAllocator.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace lufsmaxx {

namespace {

//======================================================================================================
// Guards. None of these is reached by a sane signal or tuning; they keep every result finite.

// A band weight must be positive for water-filling to have a solution. Zero, negative and
// not-a-number weights count as this (the band then gets almost none of the ceiling), and the
// upper bound keeps the weight sum finite.
constexpr double kMinWeight = 1.0e-6;
constexpr double kMaxWeight = 1.0e6;

// A ceiling at or below zero has no solution either (the reduction would be infinite).
constexpr double kMinCeiling = 1.0e-20;

// Infinite samples are treated as the largest finite one, so the demand stays a finite number.
constexpr double kMaxSample = static_cast<double> (std::numeric_limits<float>::max());

// Amplitude ratio -> dB: 20 * log10 (r) written as (20 / ln 10) * ln (r).
constexpr double kDbPerNeper = 8.685889638065036553;

// Detector: follower states this small are inaudible by hundreds of dB. Setting them to zero keeps
// the recursions out of the denormal range.
constexpr float kFlushBelow = 1.0e-30f;

// Detector: added to the slow level before dividing, so that silence and noise-floor-sized signals
// (-120 dB) give a ratio of zero instead of 0/0.
constexpr float kLevelFloor = 1.0e-6f;

// Detector: levels above this are treated as this. It keeps the followers and their ratio finite
// for samples near the top of the float range.
constexpr float kMaxLevel = 1.0e30f;

// Detector: smallest ratioHi - ratioLo. Below it the weight is a step at ratioLo.
constexpr float kMinRatioRange = 1.0e-6f;

double usableWeight (float w) noexcept
{
    const double v = static_cast<double> (w);
    return v > kMinWeight ? std::min (v, kMaxWeight) : kMinWeight;      // not-a-number fails the test
}

/** Clamp to 0..1 where not-a-number gives 0. */
float unitRange (float v) noexcept
{
    return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
}

/** The overshooting case of one sample: writes the demand of every band that has to come down.
    The caller has already written zero for all bands.

    Water-filling is solved exactly by removing fitting bands one at a time. With all pushing bands
    in the pool the level is budget / (sum of weights). A band below its share at that level is
    taken out together with the part of the budget it uses; that can only raise the level for the
    others, so a band that fitted once fits for good. After at most kNumBands rounds nobody in the
    pool fits, and those bands are reduced to weight x level. */
void shareCeiling (const double* x, bool overshootIsPositive, double ceiling, const double* weight,
                   float* const* demandDb, int n) noexcept
{
    double mag[kNumBands];
    bool inPool[kNumBands];
    double budget = ceiling;

    for (int b = 0; b < kNumBands; ++b)
    {
        mag[b] = std::min (std::abs (x[b]), kMaxSample);
        inPool[b] = overshootIsPositive ? x[b] > 0.0 : x[b] < 0.0;
        if (! inPool[b])
            budget += mag[b];       // an opposing band makes room (a zero band adds nothing)
    }

    double level = 0.0;

    for (int round = 0; round < kNumBands; ++round)
    {
        double weightSum = 0.0;
        for (int b = 0; b < kNumBands; ++b)
            if (inPool[b])
                weightSum += weight[b];

        if (! (weightSum > 0.0))
            return;                 // every band fits: the overshoot was within rounding of the ceiling

        // Rounding can leave the budget a hair below zero when the last bands use all of it.
        level = std::max (budget, kMinCeiling) / weightSum;

        bool removedOne = false;
        for (int b = 0; b < kNumBands; ++b)
        {
            if (inPool[b] && mag[b] <= weight[b] * level)
            {
                inPool[b] = false;
                budget -= mag[b];
                removedOne = true;
            }
        }

        if (! removedOne)
            break;
    }

    for (int b = 0; b < kNumBands; ++b)
    {
        if (inPool[b])
        {
            const double db = kDbPerNeper * std::log (mag[b] / (weight[b] * level));
            demandDb[b][n] = static_cast<float> (std::max (db, 0.0));
        }
    }
}

} // namespace

//======================================================================================================

void BandAllocator::process (const float* const* bands, const float* ceiling, float* const* demandDb,
                             int numSamples, const AllocatorTuning& tuning) noexcept
{
    double weight[kNumBands];
    for (int b = 0; b < kNumBands; ++b)
        weight[b] = usableWeight (tuning.weight[b]);

    // Double precision throughout: a loud band that is mostly cancelled by an opposing one leaves a
    // budget that is a small difference of large numbers, and the demand must still land the sum on
    // the ceiling. Four floats also cannot overflow a double sum.
    for (int n = 0; n < numSamples; ++n)
    {
        double x[kNumBands];
        double sum = 0.0;
        for (int b = 0; b < kNumBands; ++b)
        {
            x[b] = static_cast<double> (bands[b][n]);
            sum += x[b];
        }

        double c = 1.0;
        if (ceiling != nullptr)
        {
            c = static_cast<double> (ceiling[n]);
            if (! (c > kMinCeiling))
                c = kMinCeiling;
        }

        for (int b = 0; b < kNumBands; ++b)
            demandDb[b][n] = 0.0f;

        // Written so that a not-a-number sum counts as "inside": no demand rather than a bad one.
        if (std::abs (sum) > c)
            shareCeiling (x, sum > 0.0, c, weight, demandDb, n);
    }
}

//======================================================================================================

void TransientDetector::prepare (double sampleRate, const LinkTuning& tuning)
{
    aUp_ = onePoleCoeff (static_cast<double> (tuning.fastAttackSec), sampleRate);
    aDown_ = onePoleCoeff (static_cast<double> (tuning.fastReleaseSec), sampleRate);
    aSlow_ = onePoleCoeff (static_cast<double> (tuning.slowSec), sampleRate);

    lo_ = tuning.ratioLo;
    hi_ = tuning.ratioHi;
    const float range = hi_ - lo_;
    scale_ = 1.0f / (range > kMinRatioRange ? range : kMinRatioRange);

    reset();
}

void TransientDetector::reset()
{
    fast_ = 0.0f;
    slow_ = 0.0f;
}

void TransientDetector::process (const float* const* x, int numChannels, int numSamples, float* weightOut) noexcept
{
    float fast = fast_;
    float slow = slow_;

    for (int n = 0; n < numSamples; ++n)
    {
        float level = 0.0f;
        for (int ch = 0; ch < numChannels; ++ch)
            level += std::abs (x[ch][n]);

        // Out of range: too large (or infinite) counts as the largest level, not-a-number as silence.
        // Either would otherwise stay in the followers for good.
        if (! (level <= kMaxLevel))
            level = level > kMaxLevel ? kMaxLevel : 0.0f;

        fast += (level > fast ? aUp_ : aDown_) * (level - fast);
        slow += aSlow_ * (level - slow);

        if (fast < kFlushBelow) fast = 0.0f;
        if (slow < kFlushBelow) slow = 0.0f;

        const float ratio = fast / (slow + kLevelFloor);
        weightOut[n] = unitRange ((ratio - lo_) * scale_);
    }

    fast_ = fast;
    slow_ = slow;
}

//======================================================================================================

void StereoLinker::process (float* const* demandDb, int numChannels, int numSamples, float sustainLink,
                            float transientLink, const float* transientWeight) noexcept
{
    if (numChannels < 2)
        return;                     // nothing to link to

    const float linkSpan = transientLink - sustainLink;

    for (int n = 0; n < numSamples; ++n)
    {
        // Kept inside 0..1: a link below 0 would take a channel under its own demand and break the
        // ceiling, one above 1 would reduce more than the loudest channel asks for.
        const float weight = transientWeight != nullptr ? transientWeight[n] : 0.0f;
        const float link = unitRange (sustainLink + weight * linkSpan);

        float largest = 0.0f;
        for (int ch = 0; ch < numChannels; ++ch)
            largest = std::max (largest, demandDb[ch][n]);

        // The channel that holds the largest demand keeps it exactly at any link (its difference is
        // zero). Fully linked, the others get that very value, not one that is a rounding step off,
        // so linked channels receive bit-identical gain.
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const float d = demandDb[ch][n];
            demandDb[ch][n] = link >= 1.0f ? largest : d + link * (largest - d);
        }
    }
}

} // namespace lufsmaxx
