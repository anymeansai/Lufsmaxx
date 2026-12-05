// SpeedSelector (docs/DESIGN.md, "SpeedSelector").
//
// Two clocks. The full rate fs is what process() is called at and what the index comes out at. The
// analysis runs at the base rate fb = fs / R, R = rateFactor(fs): the input is low-passed and every
// R-th sample is taken, and the demand, the candidate banks, the rings, the transforms and the ear
// model all work on those. The analysis then costs the same per second at 192 kHz as at 48 kHz, and
// the frame (frameSec at fb) covers the same time at every rate. The ear model's band ends below
// fb/2 anyway, so nothing it could judge is lost.
//
// The transforms of one frame are not all done at the hop boundary where the frame is complete.
// The frame is handed to K+1 "units" per channel (the input with its mask, then each candidate),
// spread evenly over the following hop, and its decision is taken at the end of that hop. That
// costs one hop of latency and turns one large burst of work per hop into small, regular pieces.
// The rings are 2N long, so the next hop is written without touching the frame being analysed.
// Which unit runs when depends only on the sample count since reset(), never on the block size, and
// the decision only takes effect at a hop boundary, so the output stays block-size invariant.
//
// The floor can depend on how tonal the input is: the input unit of each channel adds its power
// spectrum over the tonality band, the last one turns the sum into a spectral flatness and smooths
// the tonality from it, and the decision at the end of the hop uses the floor that gives.
//
// Sustained limiting can raise the floor further (the sustain lift): a follower counts, hop by hop,
// whether limiting is still going on, and at a higher Character the floor climbs with it, so the
// release after a long loud passage grows. The audibility scores cannot ask for this themselves: a
// faster release always leaves less of a gain change behind once the loud part has ended.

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

// Guards for the decimation filter, not tunings: whatever decimateBandHz asks for, the transition
// band keeps at least this share of fb, and the filter at most this many taps.
constexpr double kMinTransitionShare = 0.05;
constexpr int kMaxDecimTaps = 2047;
constexpr double kMaxAttenuationDb = 200.0;
constexpr int kMaxStyle = 3;
constexpr float kMaxCharacter = 10.0f;

// Numerical guards. None of them shapes the sound of any real material.
constexpr double kEnergyGuard = 1.0e-20;    // keeps the level match finite when a frame is silent
constexpr double kRatioGuard = 1.0e-12;     // a frame without distortion scores -120 dB instead of -inf
constexpr float kMinMask = 1.0e-30f;        // the mask always holds internal noise; this only guards the division
constexpr float kFlushBelow = 1.0e-30f;     // ring samples smaller than this are stored as exact zero
constexpr double kPowerGuard = 1.0e-30;     // keeps the log of an empty bin finite in the flatness
constexpr double kMaxExponent = 1.0e6;      // tonality exponent: any finite value >= 0 is fine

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
    factor_ = rateFactor (sampleRate);
    const double baseRate = sampleRate / factor_;

    const double wanted = limited (static_cast<double> (selector.frameSec) * baseRate, 1.0, kMaxFrame);
    frameSize_ = std::clamp (nextPow2 (roundToInt (wanted)), kMinFrame, kMaxFrame);
    hopSize_ = frameSize_ / 4;
    fullHop_ = factor_ * hopSize_;
    ringSize_ = 2 * frameSize_;

    const auto channels = static_cast<std::size_t> (numChannels_);

    // Decimation filter, in full-rate samples. Content above fb - band folds back into 0 .. band, so
    // that is where the stopband starts; between band and fb - band it folds above band. The
    // transition is centred on fb/2, which is where the -6 dB point goes.
    decimTaps_.clear();
    int decimDelay = 0;

    if (factor_ > 1)
    {
        const double halfBase = 0.5 / factor_;      // fb/2 in cycles per full-rate sample
        const double band = limited (static_cast<double> (selector.decimateBandHz) / sampleRate, 0.0,
                                     halfBase * (1.0 - kMinTransitionShare));
        const double width = 2.0 * (halfBase - band);
        const double attenuation = limited (static_cast<double> (selector.decimateAttenuationDb), 0.0, kMaxAttenuationDb);

        int taps = std::min (kaiserLengthEstimate (attenuation, 2.0 * kPiD * width), kMaxDecimTaps);
        taps |= 1;      // odd: the delay is a whole number of samples
        decimTaps_.assign (static_cast<std::size_t> (taps), 0.0f);
        designLowpassKaiser (decimTaps_.data(), taps, halfBase, kaiserBetaForAttenuation (attenuation), 1.0);
        decimDelay = (taps - 1) / 2;
    }

    const auto decimSpan = static_cast<std::size_t> (std::max<std::size_t> (1, decimTaps_.size()));
    decimHistory_.assign (channels * 2 * decimSpan, 0.0f);

    bank_.assign (channels, EnvelopeBank {});
    delay_.assign (channels, DelayLine {});
    psycho_.assign (channels, PsychoModel {});

    for (std::size_t c = 0; c < channels; ++c)
    {
        bank_[c].prepare (baseRate, family, hopSize_);
        psycho_[c].prepare (baseRate, frameSize_, hopSize_, psycho);
    }

    numCandidates_ = bank_[0].count();
    bankLatency_ = bank_[0].latency();
    numBands_ = psycho_[0].numBands();
    numUnits_ = numChannels_ * (numCandidates_ + 1);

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

    ring_.assign (channels * rows * static_cast<std::size_t> (ringSize_), 0.0f);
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

    smoother_.prepare (2 * fullHop_ + 1);

    // Latency, in full-rate samples, of indexOut behind x. N, H and Le are base-rate counts, D is
    // the decimation filter's delay (0 for R = 1).
    //
    //   Base sample m is taken at full-rate sample mR, from the filter centred on mR - D.
    //
    //   A hop boundary falls after full-rate sample qRH - 1; base samples 0 .. qH-1 are in by then.
    //   The frame handed to the units holds base samples qH-N .. qH-1 of the rings, which hold the
    //   base input delayed by Le, and the periodic Hann window peaks on frame sample N/2: base input
    //   qH - N/2 - Le, full-rate input c = (qH - N/2 - Le) R - D. That is the sample the decision
    //   describes.
    //
    //   The decision is taken at the next boundary and held from output sample (q+1) RH until the
    //   next one replaces it RH samples later: a zero-order hold, each decision standing for one hop.
    //
    //   The Hann smoother is symmetric with 2RH+1 taps, so it delays everything by RH more.
    //
    //   Together: indexOut[n] describes input sample n - (R (Le + N/2 + 2H) + D).
    latency_ = factor_ * (bankLatency_ + frameSize_ / 2 + 2 * hopSize_) + decimDelay;

    // Floor. With tonality t in [0, 1] it is indexFloor * (1 - mix + mix * t^exponent), so it never
    // leaves [indexFloor * (1 - mix), indexFloor] (in either order for a negative floor). Before any
    // material has been analysed t is 1: the index starts where the constant floor would put it.
    const double top = numCandidates_ - 1;
    const auto indexFloor = static_cast<double> (selector.indexFloor);
    floorMix_ = limited (static_cast<double> (selector.floorTonalityMix), 0.0, 1.0);
    floorExponent_ = limited (static_cast<double> (selector.floorTonalityExponent), 0.0, kMaxExponent);
    lowest_ = static_cast<float> (limited (std::min (indexFloor, indexFloor * (1.0 - floorMix_)), 0.0, top));
    startIndex_ = static_cast<float> (limited (indexFloor, 0.0, top));

    // Tonality band, in bins of the frame at fb; DC never counts. An empty band leaves t at 1.
    const double binHz = baseRate / frameSize_;
    tonalLo_ = static_cast<int> (std::ceil (limited (static_cast<double> (selector.floorLowHz) / binHz, 1.0, frameSize_ / 2)));
    const auto tonalHi = static_cast<int> (std::floor (limited (static_cast<double> (selector.floorHighHz) / binHz, 0.0, frameSize_ / 2)));
    tonalCount_ = std::max (0, tonalHi - tonalLo_ + 1);
    tonalPower_.assign (static_cast<std::size_t> (std::max (1, tonalCount_)), 0.0f);

    const double hopSec = hopSize_ / baseRate;
    const auto smoothSec = static_cast<double> (selector.floorSmoothSec);
    tonalCoeff_ = smoothSec > 0.0 ? std::exp (-hopSec / smoothSec) : 0.0;

    // Sustain lift. The follower moves once per hop; a time of 0 or less makes it jump.
    const auto perHop = [hopSec] (float seconds)
    {
        const auto s = static_cast<double> (seconds);
        return s > 0.0 ? std::exp (-hopSec / s) : 0.0;
    };
    liftMax_ = limited (static_cast<double> (selector.sustainLift), 0.0, top);
    liftCurve_ = limited (static_cast<double> (selector.sustainLiftCurve), 0.0, kMaxExponent);
    updateLiftScale();
    sustainRise_ = perHop (selector.sustainRiseSec);
    sustainFall_ = perHop (selector.sustainFallSec);

    reset();
}

void SpeedSelector::reset()
{
    for (auto& b : bank_) b.reset();
    for (auto& d : delay_) d.reset();
    for (auto& p : psycho_) p.reset();

    std::fill (ring_.begin(), ring_.end(), 0.0f);
    std::fill (decimHistory_.begin(), decimHistory_.end(), 0.0f);
    std::fill (ratioSum_.begin(), ratioSum_.end(), 0.0);

    ringPos_ = 0;
    hopCount_ = 0;
    decimPos_ = 0;
    decimPhase_ = 0;
    sinceDemand_ = frameSize_;
    held_ = startIndex_;
    smoother_.reset (startIndex_);
    tonality_ = 1.0;
    sustain_ = 0.0;
    activeLinked_ = linked_;

    frameStart_ = 0;
    nextUnit_ = numUnits_;      // nothing to analyse before the first hop has ended
    pendingLimiting_ = false;
    energyX_ = 0.0;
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
    updateLiftScale();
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
        // The units whose time has come. Their place in the hop is fixed by the sample count, and
        // whatever they compute only takes effect at the end of the hop.
        while (nextUnit_ < numUnits_ && unitStart (nextUnit_) <= hopCount_)
            runUnit (nextUnit_++);

        // A new link mode starts with a hop, so every sample of a frame's demand used the same one.
        if (hopCount_ == 0)
            activeLinked_ = linked_;

        const int stop = nextUnit_ < numUnits_ ? std::min (fullHop_, unitStart (nextUnit_)) : fullHop_;
        const int n = std::min (numSamples - done, stop - hopCount_);
        runSegment (x, done, n, indexOut + done);

        done += n;
        hopCount_ += n;

        if (hopCount_ == fullHop_)
        {
            hopCount_ = 0;
            endOfHop();
        }
    }
}

int SpeedSelector::unitStart (int unit) const noexcept
{
    return static_cast<int> ((static_cast<long long> (unit) * fullHop_) / numUnits_);
}

int SpeedSelector::decimate (const float* const* x, int offset, int numSamples) noexcept
{
    const int numCh = numChannels_;
    const std::ptrdiff_t hop = hopSize_;

    if (factor_ == 1)
    {
        for (int c = 0; c < numCh; ++c)
        {
            const float* in = x[c] + offset;
            float* dst = delayed_.data() + c * hop;

            for (int i = 0; i < numSamples; ++i)
                dst[i] = sanitise (in[i]);
        }

        return numSamples;
    }

    // Every input goes into the history twice, taps apart, so the last `taps` inputs always sit in
    // one run starting at pos + 1, oldest first. A base sample is taken on phase 0.
    const int taps = static_cast<int> (decimTaps_.size());
    const float* const h = decimTaps_.data();
    int taken = 0, pos = decimPos_, phase = decimPhase_;

    for (int c = 0; c < numCh; ++c)
    {
        const float* in = x[c] + offset;
        float* dst = delayed_.data() + c * hop;
        float* history = decimHistory_.data() + static_cast<std::ptrdiff_t> (c) * 2 * taps;
        pos = decimPos_;
        phase = decimPhase_;
        taken = 0;

        for (int i = 0; i < numSamples; ++i)
        {
            const float v = sanitise (in[i]);
            history[pos] = v;
            history[pos + taps] = v;

            if (phase == 0)
            {
                const float* const window = history + pos + 1;
                float acc = 0.0f;
                for (int j = 0; j < taps; ++j)
                    acc += h[j] * window[j];

                dst[taken++] = acc;
            }

            if (++pos == taps)
                pos = 0;

            if (++phase == factor_)
                phase = 0;
        }
    }

    decimPos_ = pos;
    decimPhase_ = phase;
    return taken;
}

void SpeedSelector::runSegment (const float* const* x, int offset, int fullSamples, float* indexOut) noexcept
{
    const int numCh = numChannels_;
    const int numK = numCandidates_;
    const std::ptrdiff_t hop = hopSize_;
    const std::ptrdiff_t n = ringSize_;
    const int wrap = ringSize_ - 1;

    // ---- Base-rate input and demand -----------------------------------------------------------
    // A segment never crosses a hop boundary, and a hop takes exactly H base samples.
    const int numSamples = decimate (x, offset, fullSamples);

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
    for (int c = 0; c < numCh && numSamples > 0; ++c)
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

    // ---- Index out, at the full rate: the decision in force, smoothed --------------------------
    std::fill_n (indexOut, fullSamples, held_);
    smoother_.process (indexOut, indexOut, fullSamples);

    // The smoother mixes values that are all in range; this only catches its last-bit rounding.
    const auto top = static_cast<double> (numK - 1);

    for (int i = 0; i < fullSamples; ++i)
        indexOut[i] = static_cast<float> (limited (static_cast<double> (indexOut[i]), lowest_, top));
}

double SpeedSelector::transformRow (const float* row, float* re, float* im) noexcept
{
    const int n = frameSize_;
    const int wrap = ringSize_ - 1;
    const float* w = window_.data();
    float* frame = frame_.data();

    // The pending frame runs from frameStart_ round to its newest sample.
    for (int i = 0; i < n; ++i)
        frame[i] = row[(frameStart_ + i) & wrap] * w[i];

    fft_.forward (frame, re, im);

    double energy = 0.0;

    for (int b = 0; b <= n / 2; ++b)
        energy += static_cast<double> (re[b]) * re[b] + static_cast<double> (im[b]) * im[b];

    return energy;
}

void SpeedSelector::endOfHop() noexcept
{
    // Every unit starts inside the hop, so they have all run by now; this only makes sure of it.
    while (nextUnit_ < numUnits_)
        runUnit (nextUnit_++);

    // Sustain follower: did the hop that just ended hold any limiting?
    const bool limitedHop = sinceDemand_ < hopSize_;
    const double target = limitedHop ? 1.0 : 0.0;
    sustain_ = target + (limitedHop ? sustainRise_ : sustainFall_) * (sustain_ - target);

    // The frame analysed during the hop that just ended. Nothing limited in it: every candidate
    // was the plain input and there was nothing to choose between, so the decision in force stays.
    if (pendingLimiting_)
        held_ = decide();

    // The frame that ends here goes to the units of the next hop.
    frameStart_ = (ringPos_ - frameSize_) & (ringSize_ - 1);
    pendingLimiting_ = sinceDemand_ < frameSize_;
    std::fill (ratioSum_.begin(), ratioSum_.end(), 0.0);
    nextUnit_ = 0;
}

void SpeedSelector::runUnit (int unit) noexcept
{
    const int rowsPerChannel = numCandidates_ + 1;
    const int c = unit / rowsPerChannel;
    const int row = unit % rowsPerChannel;
    const int bins = frameSize_ / 2 + 1;
    const float* rows = ring_.data() + static_cast<std::ptrdiff_t> (c) * rowsPerChannel * ringSize_;
    auto& psycho = psycho_[static_cast<std::size_t> (c)];

    if (row == 0)
    {
        // The ear model runs on every hop, not only while limiting: its forward masking and
        // smoothing are timed in frames, and skipped frames would leave stale masking behind.
        // The channel's candidate units follow this one directly, so xRe_, xIm_, energyX_ and
        // mask_ hold this channel's input until they are done.
        energyX_ = transformRow (rows, xRe_.data(), xIm_.data());

        for (int b = 0; b < bins; ++b)
            power_[static_cast<std::size_t> (b)] = xRe_[static_cast<std::size_t> (b)] * xRe_[static_cast<std::size_t> (b)]
                                                 + xIm_[static_cast<std::size_t> (b)] * xIm_[static_cast<std::size_t> (b)];

        psycho.maskingThreshold (power_.data(), mask_.data());
        addTonality (c);
        return;
    }

    if (! pendingLimiting_)
        return;

    const int k = row - 1;
    const double energyY = transformRow (rows + static_cast<std::ptrdiff_t> (row) * ringSize_, yRe_.data(), yIm_.data());

    // Level-match the candidate to the input first: a plain change of level is what the
    // limiter is for and is not distortion.
    const auto match = static_cast<float> (std::sqrt ((energyX_ + kEnergyGuard) / (energyY + kEnergyGuard)));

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

void SpeedSelector::addTonality (int channel) noexcept
{
    if (tonalCount_ == 0)
        return;

    const int count = tonalCount_;
    const float* p = power_.data() + tonalLo_;
    float* acc = tonalPower_.data();

    if (channel == 0)
        std::copy_n (p, count, acc);
    else
        for (int i = 0; i < count; ++i)
            acc[i] += p[i];

    if (channel < numChannels_ - 1)
        return;

    // Spectral flatness of the frame over the band: geometric over arithmetic mean of the power.
    double sum = 0.0, logSum = 0.0;

    for (int i = 0; i < count; ++i)
    {
        const auto v = static_cast<double> (acc[i]);
        sum += v;
        logSum += std::log (v + kPowerGuard);
    }

    // A silent frame says nothing about the material: the tonality stays as it was.
    if (! (sum > kEnergyGuard))
        return;

    const double flatnessDb = (10.0 / std::log (10.0)) * (logSum / count - std::log (sum / count + kPowerGuard));
    const auto noiseDb = static_cast<double> (tuning_.floorNoiseFlatnessDb);
    const auto toneDb = static_cast<double> (tuning_.floorToneFlatnessDb);
    const double t = toneDb != noiseDb ? limited ((flatnessDb - noiseDb) / (toneDb - noiseDb), 0.0, 1.0)
                                       : (flatnessDb < toneDb ? 1.0 : 0.0);

    tonality_ = t + tonalCoeff_ * (tonality_ - t);
}

double SpeedSelector::tonalWeight() const noexcept
{
    return 1.0 - floorMix_ + floorMix_ * std::pow (tonality_, floorExponent_);
}

double SpeedSelector::floorInForce() const noexcept
{
    // With mix 0 the weight is exactly 1: the constant floor, bit for bit.
    return static_cast<double> (tuning_.indexFloor) * tonalWeight();
}

void SpeedSelector::updateLiftScale() noexcept
{
    // pow is only reached with a lift to scale, so a lift of 0 costs nothing per call.
    const double share = static_cast<double> (character_) / static_cast<double> (kMaxCharacter);
    liftScale_ = liftMax_ > 0.0 ? liftMax_ * std::pow (share, liftCurve_) : 0.0;
}

double SpeedSelector::liftInForce() const noexcept
{
    return liftScale_ > 0.0 ? liftScale_ * sustain_ * tonalWeight() : 0.0;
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

    // The floor, raised by the sustain lift. Without a lift this is the floor itself, bit for bit.
    const double floorNow = floorInForce();
    const double lift = liftInForce();
    f = std::max (f, lift > 0.0 ? floorNow + lift : floorNow);

    // Style: above the cap, slower candidates are reached only at capSlope of the rate.
    const auto style = static_cast<std::size_t> (style_);
    const double capShare = static_cast<double> (tuning_.capBase[style])
                          + static_cast<double> (tuning_.capPerCharacter[style]) * character;
    const double cap = top * limited (capShare, 0.0, 1.0);

    if (f > cap)
        f = cap + static_cast<double> (tuning_.capSlope) * (f - cap);

    // The floor is a hard bound, so the final clamp uses it. As long as the floor is at or below
    // the cap this is the plain clamp to [0, K-1].
    return static_cast<float> (limited (f, limited (floorNow, 0.0, top), top));
}

} // namespace lufsmaxx
