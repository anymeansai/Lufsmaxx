#include "lufsmaxx/SpeedSelector.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "lufsmaxx/util/Math.h"
#include "lufsmaxx/util/Window.h"

namespace lufsmaxx {

namespace {

constexpr int kMinFrame = 256;
constexpr int kMaxFrame = 16384;
constexpr int kMaxStyle = 3;
constexpr float kMaxCharacter = 10.0f;

// Numerical guards. None of them shapes the sound of any real material.
constexpr double kEnergyGuard = 1.0e-20;    // keeps the level match finite when a frame is silent
constexpr double kRatioGuard = 1.0e-12;     // a frame without distortion scores -120 dB instead of -inf
constexpr float kMinMask = 1.0e-30f;        // the mask always holds internal noise; this only guards the division
constexpr float kFlushBelow = 1.0e-30f;     // ring samples smaller than this are stored as exact zero

// Inputs are analysed as if they stopped at 120 dB over the ceiling. Up to there every power sum
// fits in float with room to spare even for the largest frame; beyond it the selector's answer
// could not change anyway, since every candidate is then limiting all the time. NaN counts as
// silence and +-Inf as the limit, so neither reaches the banks or the transforms.
constexpr float kLevelLimit = 1.0e6f;

inline float sanitise (float v) noexcept
{
    if (v >= -kLevelLimit && v <= kLevelLimit)
        return v;

    return v > 0.0f ? kLevelLimit : (v < 0.0f ? -kLevelLimit : 0.0f);
}

inline float flushed (float v) noexcept
{
    return std::abs (v) < kFlushBelow ? 0.0f : v;
}

/** Limits v to [lo, hi]; written so that NaN lands on lo. */
inline double limited (double v, double lo, double hi) noexcept
{
    v = v > lo ? v : lo;
    return v < hi ? v : hi;
}

/** Demand in dB: how far |p| is over the ceiling, 0 at or below it. */
inline float demandDb (float peak) noexcept
{
    return peak > 1.0f ? linToDb (peak) : 0.0f;
}

} // namespace

void SpeedSelector::prepare (double sampleRate, int numChannels, int maxBlockSize, const SpeedFamilyTuning& family,
                             const SelectorTuning& selector, const PsychoTuning& psycho)
{
    // Work happens in pieces that end on hop boundaries, so H bounds every internal buffer and any
    // host block size is handled by splitting it.
    static_cast<void> (maxBlockSize);

    tuning_ = selector;
    numChannels_ = std::clamp (numChannels, 1, kMaxChannels);

    const double wanted = limited (static_cast<double> (selector.frameSec) * sampleRate, 1.0, kMaxFrame);
    frameSize_ = std::clamp (nextPow2 (roundToInt (wanted)), kMinFrame, kMaxFrame);
    hopSize_ = frameSize_ / 4;

    const auto channels = static_cast<std::size_t> (numChannels_);

    bank_.assign (channels, EnvelopeBank {});
    delay_.assign (channels, DelayLine {});
    psycho_.assign (channels, PsychoModel {});

    for (std::size_t c = 0; c < channels; ++c)
    {
        bank_[c].prepare (sampleRate, family, hopSize_);
        psycho_[c].prepare (sampleRate, frameSize_, hopSize_, psycho);
    }

    numCandidates_ = bank_[0].count();
    bankLatency_ = bank_[0].latency();
    numBands_ = psycho_[0].numBands();

    for (auto& d : delay_)
        d.prepare (bankLatency_);

    fft_.prepare (frameSize_);
    window_.assign (static_cast<std::size_t> (frameSize_), 0.0f);
    hannWindowPeriodic (window_.data(), frameSize_);

    const auto n = static_cast<std::size_t> (frameSize_);
    const auto bins = n / 2 + 1;
    const auto hop = static_cast<std::size_t> (hopSize_);
    const auto rows = static_cast<std::size_t> (numCandidates_ + 1);
    const auto bands = static_cast<std::size_t> (std::max (1, numBands_));

    ring_.assign (channels * rows * n, 0.0f);
    demand_.assign (channels * hop, 0.0f);
    delayed_.assign (channels * hop, 0.0f);
    frame_.assign (n, 0.0f);
    xRe_.assign (bins, 0.0f);
    xIm_.assign (bins, 0.0f);
    yRe_.assign (bins, 0.0f);
    yIm_.assign (bins, 0.0f);
    power_.assign (bins, 0.0f);
    mask_.assign (bands, 0.0f);
    bands_.assign (bands, 0.0f);
    ratioSum_.assign (static_cast<std::size_t> (numCandidates_), 0.0);
    score_.assign (static_cast<std::size_t> (numCandidates_), 0.0);

    smoother_.prepare (2 * hopSize_ + 1);

    // Latency, in input samples, of indexOut behind x:
    //
    //   The decision taken after sample t (t+1 a multiple of H) analyses ring samples t-N+1 .. t.
    //   The rings hold the input delayed by Le, so these are input samples t-N+1-Le .. t-Le, and
    //   the periodic Hann window peaks on frame sample N/2: input sample c = t+1-N/2-Le. That is
    //   the sample the decision describes.
    //
    //   The decision is held from output sample t+1 = c + Le + N/2 until the next one replaces it
    //   H samples later: a zero-order hold, each decision standing for the hop that starts at its
    //   frame centre.
    //
    //   The Hann smoother is symmetric with 2H+1 taps, so it delays everything by H more.
    //
    //   Together: indexOut[n] describes input sample n - (Le + N/2 + H).
    latency_ = bankLatency_ + frameSize_ / 2 + hopSize_;

    lowest_ = static_cast<float> (limited (static_cast<double> (selector.indexFloor), 0.0, numCandidates_ - 1));

    reset();
}

void SpeedSelector::reset()
{
    for (auto& b : bank_) b.reset();
    for (auto& d : delay_) d.reset();
    for (auto& p : psycho_) p.reset();

    std::fill (ring_.begin(), ring_.end(), 0.0f);

    ringPos_ = 0;
    hopCount_ = 0;
    sinceDemand_ = frameSize_;
    held_ = lowest_;
    smoother_.reset (lowest_);
    activeLinked_ = linked_;
}

int SpeedSelector::latency() const noexcept
{
    return latency_;
}

void SpeedSelector::setControls (float character, int style, bool linked) noexcept
{
    character_ = static_cast<float> (limited (static_cast<double> (character), 0.0, kMaxCharacter));
    style_ = std::clamp (style, 0, kMaxStyle);
    linked_ = linked;
}

void SpeedSelector::process (const float* const* x, int numSamples, float* indexOut) noexcept
{
    if (numSamples <= 0)
        return;

    if (frameSize_ == 0)
    {
        std::fill_n (indexOut, numSamples, 0.0f);
        return;
    }

    int done = 0;

    while (done < numSamples)
    {
        // A new link mode starts with a hop, so every sample of a frame's demand used the same one.
        if (hopCount_ == 0)
            activeLinked_ = linked_;

        const int n = std::min (numSamples - done, hopSize_ - hopCount_);
        runSegment (x, done, n, indexOut + done);

        done += n;
        hopCount_ += n;

        if (hopCount_ == hopSize_)
        {
            hopCount_ = 0;
            endOfHop();
        }
    }
}

void SpeedSelector::runSegment (const float* const* x, int offset, int numSamples, float* indexOut) noexcept
{
    const int numCh = numChannels_;
    const int numK = numCandidates_;
    const std::ptrdiff_t hop = hopSize_;
    const std::ptrdiff_t n = frameSize_;
    const int wrap = frameSize_ - 1;

    // ---- Input and demand ------------------------------------------------------------------
    for (int c = 0; c < numCh; ++c)
    {
        const float* in = x[c] + offset;
        float* dst = delayed_.data() + c * hop;

        for (int i = 0; i < numSamples; ++i)
            dst[i] = sanitise (in[i]);
    }

    int lastDemand = -1;

    if (activeLinked_ && numCh > 1)
    {
        const float* a = delayed_.data();
        const float* b = delayed_.data() + hop;

        for (int i = 0; i < numSamples; ++i)
        {
            const float d = demandDb (std::max (std::abs (a[i]), std::abs (b[i])));
            demand_[static_cast<std::size_t> (i)] = d;
            demand_[static_cast<std::size_t> (hop + i)] = d;
            lastDemand = d > 0.0f ? i : lastDemand;
        }
    }
    else
    {
        for (int c = 0; c < numCh; ++c)
        {
            const float* in = delayed_.data() + c * hop;
            float* d = demand_.data() + c * hop;

            for (int i = 0; i < numSamples; ++i)
            {
                d[i] = demandDb (std::abs (in[i]));
                lastDemand = d[i] > 0.0f ? std::max (lastDemand, i) : lastDemand;
            }
        }
    }

    sinceDemand_ = lastDemand >= 0 ? numSamples - 1 - lastDemand : std::min (sinceDemand_ + numSamples, frameSize_);

    // ---- Candidates, delayed audio and their products into the rings ------------------------
    for (int c = 0; c < numCh; ++c)
    {
        auto& bank = bank_[static_cast<std::size_t> (c)];
        float* audio = delayed_.data() + c * hop;

        bank.process (demand_.data() + c * hop, numSamples);
        delay_[static_cast<std::size_t> (c)].process (audio, audio, numSamples);

        float* rows = ring_.data() + c * (numK + 1) * n;

        for (int i = 0; i < numSamples; ++i)
            rows[(ringPos_ + i) & wrap] = flushed (audio[i]);

        for (int k = 0; k < numK; ++k)
        {
            const float* gr = bank.candidate (k);
            float* row = rows + (k + 1) * n;

            for (int i = 0; i < numSamples; ++i)
            {
                const float g = gr[i];
                row[(ringPos_ + i) & wrap] = flushed (g > 0.0f ? audio[i] * dbToLin (-g) : audio[i]);
            }
        }
    }

    ringPos_ = (ringPos_ + numSamples) & wrap;

    // ---- Index out: the decision in force, smoothed ------------------------------------------
    std::fill_n (indexOut, numSamples, held_);
    smoother_.process (indexOut, indexOut, numSamples);

    // The smoother mixes values that are all in range; this only catches its last-bit rounding.
    const auto top = static_cast<double> (numK - 1);

    for (int i = 0; i < numSamples; ++i)
        indexOut[i] = static_cast<float> (limited (static_cast<double> (indexOut[i]), lowest_, top));
}

double SpeedSelector::transformRow (const float* row, float* re, float* im) noexcept
{
    const int n = frameSize_;
    const int wrap = n - 1;
    const float* w = window_.data();
    float* frame = frame_.data();

    // ringPos_ is the oldest sample: the frame runs from there round to the newest.
    for (int i = 0; i < n; ++i)
        frame[i] = row[(ringPos_ + i) & wrap] * w[i];

    fft_.forward (frame, re, im);

    double energy = 0.0;

    for (int b = 0; b <= n / 2; ++b)
        energy += static_cast<double> (re[b]) * re[b] + static_cast<double> (im[b]) * im[b];

    return energy;
}

void SpeedSelector::endOfHop() noexcept
{
    // Nothing to limit in the whole frame: every candidate is the plain input and there is nothing
    // to choose between, so the decision in force stays.
    const bool limiting = sinceDemand_ < frameSize_;

    const int numK = numCandidates_;
    const int bins = frameSize_ / 2 + 1;
    const std::ptrdiff_t n = frameSize_;

    std::fill (ratioSum_.begin(), ratioSum_.end(), 0.0);

    for (int c = 0; c < numChannels_; ++c)
    {
        const float* rows = ring_.data() + c * (numK + 1) * n;
        auto& psycho = psycho_[static_cast<std::size_t> (c)];

        // The ear model runs on every hop, not only while limiting: its forward masking and
        // smoothing are timed in frames, and skipped frames would leave stale masking behind.
        const double energyX = transformRow (rows, xRe_.data(), xIm_.data());

        for (int b = 0; b < bins; ++b)
            power_[static_cast<std::size_t> (b)] = xRe_[static_cast<std::size_t> (b)] * xRe_[static_cast<std::size_t> (b)]
                                                 + xIm_[static_cast<std::size_t> (b)] * xIm_[static_cast<std::size_t> (b)];

        psycho.maskingThreshold (power_.data(), mask_.data());

        if (! limiting)
            continue;

        for (int k = 0; k < numK; ++k)
        {
            const double energyY = transformRow (rows + (k + 1) * n, yRe_.data(), yIm_.data());

            // Level-match the candidate to the input first: a plain change of level is what the
            // limiter is for and is not distortion.
            const auto match = static_cast<float> (std::sqrt ((energyX + kEnergyGuard) / (energyY + kEnergyGuard)));

            for (int b = 0; b < bins; ++b)
            {
                const auto s = static_cast<std::size_t> (b);
                const float dr = xRe_[s] - match * yRe_[s];
                const float di = xIm_[s] - match * yIm_[s];
                power_[s] = dr * dr + di * di;
            }

            psycho.groupToBands (power_.data(), bands_.data());

            double sum = 0.0;

            for (int b = 0; b < numBands_; ++b)
                sum += static_cast<double> (bands_[static_cast<std::size_t> (b)])
                     / static_cast<double> (std::max (mask_[static_cast<std::size_t> (b)], kMinMask));

            ratioSum_[static_cast<std::size_t> (k)] += sum;
        }
    }

    if (limiting)
        held_ = decide();
}

float SpeedSelector::decide() noexcept
{
    const int numK = numCandidates_;
    const double top = numK - 1;
    const double norm = 1.0 / (static_cast<double> (std::max (1, numBands_)) * numChannels_);
    const double penalty = tuning_.slowPenaltyDbPerStep;
    const double character = character_;

    // Score: audibility of each candidate's distortion, made a little worse for every step slower.
    double* score = score_.data();

    for (int k = 0; k < numK; ++k)
    {
        const double nmrDb = 10.0 * std::log10 (ratioSum_[static_cast<std::size_t> (k)] * norm + kRatioGuard);
        score[k] = nmrDb + k * penalty;
    }

    // The fastest candidate under the tolerance wins. Between it and the one before, the index
    // goes as far as the tolerance crossing, so the result moves smoothly as the scores move.
    const double tolerance = tuning_.toleranceDbAtZero + tuning_.toleranceDbPerUnit * character;
    double f = -1.0;

    for (int k = 0; k < numK; ++k)
    {
        if (score[k] < tolerance)
        {
            f = k == 0 ? 0.0
                       : (k - 1) + limited ((tolerance - score[k - 1]) / (score[k] - score[k - 1]), 0.0, 1.0);
            break;
        }
    }

    // None is clean enough: the least audible one.
    if (f < 0.0)
    {
        int best = 0;

        for (int k = 1; k < numK; ++k)
            best = score[k] < score[best] ? k : best;

        f = best;
    }

    f = std::max (f, static_cast<double> (tuning_.indexFloor));

    // Style: above the cap, slower candidates are reached only at capSlope of the rate.
    const auto style = static_cast<std::size_t> (style_);
    const double capShare = static_cast<double> (tuning_.capBase[style])
                          + static_cast<double> (tuning_.capPerCharacter[style]) * character;
    const double cap = top * limited (capShare, 0.0, 1.0);

    if (f > cap)
        f = cap + static_cast<double> (tuning_.capSlope) * (f - cap);

    // The floor is a hard bound, so the final clamp uses it. As long as the floor is at or below
    // the cap this is the plain clamp to [0, K-1].
    return static_cast<float> (limited (f, lowest_, top));
}

} // namespace lufsmaxx
