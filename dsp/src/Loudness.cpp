// Loudness and true-peak meter after ITU-R BS.1770-4, with the meter conventions of EBU Tech 3341.
// Every number in this file comes from those two documents unless a comment says otherwise.

#include "lufsmaxx/Loudness.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace lufsmaxx {

namespace {

constexpr double kPi = 3.14159265358979323846;

// --- K-weighting -------------------------------------------------------------------------------
// The standard only publishes the two biquads for 48 kHz. Solving the bilinear transform
// backwards from that table gives the analogue filters below; prepare() transforms them forwards
// again at the actual sample rate, so every rate gets the response the standard has at 48 kHz.
// Both stages have the form (gHigh s^2 + gMid s/Q + gLow) / (s^2 + s/Q + 1), s relative to the corner.
constexpr double kReferenceRate = 48000.0;

// Stage 1, high shelf (the acoustic effect of the head): gLow = 1.
constexpr double kShelfHz = 1681.974450955533;
constexpr double kShelfQ = 0.7071752369554196;
constexpr double kShelfHighGainDb = 3.999843853973347;
constexpr double kShelfMidGainDb = 1.998589075636731;

// Stage 2, high-pass: gMid = gLow = 0. The table's numerator at 48 kHz is exactly 1, -2, 1,
// which leaves the pass band slightly above unity; highPassGain() keeps that gain at every rate.
constexpr double kHighPassHz = 38.13547087602444;
constexpr double kHighPassQ = 0.5003270373238773;

// --- Loudness ----------------------------------------------------------------------------------
constexpr double kLoudnessOffset = -0.691;                      // LUFS = offset + 10 log10 (sum of weighted mean squares)
constexpr double kChannelWeight[kMaxChannels] = { 1.0, 1.0 };   // left, right
constexpr double kSubBlockSec = 0.1;                            // step between gating blocks (400 ms, 75 % overlap)
constexpr int kMomentarySubBlocks = 4;                          // 400 ms: the momentary window and one gating block
constexpr int kShortTermSubBlocks = 30;                         // 3 s
constexpr double kAbsoluteGateLufs = -70.0;
constexpr double kRelativeGateLu = -10.0;

// Programme length is unbounded, so gating blocks are binned by loudness instead of stored. Our
// own choices, not from the standard:
//   - Bins of 0.01 LU. The one bin the relative gate falls into is kept or dropped whole (see
//     addGatingBlock()), and on programme that sits near the gate for a while that bin can hold
//     several per cent of the blocks: at 0.1 LU it moved the reading up to 0.18 LU from the
//     standard's gating, outside the 0.1 LU of EBU Tech 3341.
//   - A top at +130 LUFS, above anything an input within +-1e6 (120 dB over full scale, the
//     engine's input guard) can reach: a Nyquist tone of that size in both channels, with the
//     4 dB the K-weighting gives it, reads +126.4 LUFS. With the top at +10 LUFS everything
//     louder shared one bin and the relative gate stopped working there.
// The top bin also takes anything louder still; its blocks are then kept or dropped together.
constexpr double kHistogramTopLufs = 130.0;
constexpr double kBinsPerLu = 100.0;

// Filter states this small are inaudible by hundreds of dB; zeroing them keeps the recursion out
// of the denormal range and lets silence reach exact zero.
constexpr double kFlushBelow = 1e-30;

// --- True peak ---------------------------------------------------------------------------------
// The standard asks for an oversampled rate of at least 192 kHz: 4x for the base rates, less above.
constexpr int kBaseOversampling = 4;
constexpr double kDoubleRateHz = 88200.0;       // from here 2x is enough
constexpr double kQuadRateHz = 176400.0;        // from here the samples themselves are enough

// Our own choice, not from the standard: Kaiser window shape for the interpolator. About 50 dB of
// stop band keeps the reading within 0.03 dB up to a quarter of the sample rate, and the narrow
// transition that comes with it limits the droop near Nyquist (0.65 dB at 0.4 fs).
constexpr double kKaiserBeta = 5.0;

inline double dbToGain (double db) noexcept { return std::pow (10.0, db / 20.0); }

inline double lufsOf (double energy) noexcept { return kLoudnessOffset + 10.0 * std::log10 (energy); }

/** Zeroes a biquad's two states once both have died away. They go together or not at all: the
    states of the high-pass are large and nearly cancel, so zeroing one alone would leave the
    other as a fresh impulse, and the filter would keep itself ringing at the threshold for good. */
inline void flushTogether (double& s1, double& s2) noexcept
{
    if (std::abs (s1) < kFlushBelow && std::abs (s2) < kFlushBelow)
    {
        s1 = 0.0;
        s2 = 0.0;
    }
}

/** Zeroth-order modified Bessel function of the first kind, by its power series. */
double besselI0 (double x) noexcept
{
    const double q = 0.25 * x * x;
    double sum = 1.0, term = 1.0;
    for (int k = 1; term > sum * std::numeric_limits<double>::epsilon(); ++k)
    {
        term *= q / (static_cast<double> (k) * static_cast<double> (k));
        sum += term;
    }
    return sum;
}

/** Kaiser window at position r, where r = +-1 are the window's ends. */
double kaiser (double r) noexcept
{
    return besselI0 (kKaiserBeta * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (kKaiserBeta);
}

/** Pass-band gain of the high-pass stage: what makes its 48 kHz numerator come out as 1, -2, 1. */
double highPassGain() noexcept
{
    const double k = std::tan (kPi * kHighPassHz / kReferenceRate);
    return 1.0 + k / kHighPassQ + k * k;
}

int histogramSize() noexcept
{
    return static_cast<int> (std::lround ((kHistogramTopLufs - kAbsoluteGateLufs) * kBinsPerLu));
}

/** Bin of a loudness above the absolute gate. */
int binOf (double lufs, int numBins) noexcept
{
    const double position = std::floor ((lufs - kAbsoluteGateLufs) * kBinsPerLu);
    return static_cast<int> (std::clamp (position, 0.0, static_cast<double> (numBins - 1)));
}

} // namespace

/** Bilinear transform of (gainHigh s^2 + gainMid s/q + gainLow) / (s^2 + s/q + 1), pre-warped so
    that the corner frequency lands exactly on cornerHz. */
LoudnessMeter::Biquad LoudnessMeter::bilinear (double cornerHz, double q, double gainHigh, double gainMid, double gainLow, double sampleRate) noexcept
{
    const double k = std::tan (kPi * cornerHz / sampleRate);
    const double kOverQ = k / q;
    const double kSquared = k * k;
    const double norm = 1.0 / (1.0 + kOverQ + kSquared);

    Biquad c;
    c.b0 = (gainHigh + gainMid * kOverQ + gainLow * kSquared) * norm;
    c.b1 = 2.0 * (gainLow * kSquared - gainHigh) * norm;
    c.b2 = (gainHigh - gainMid * kOverQ + gainLow * kSquared) * norm;
    c.a1 = 2.0 * (kSquared - 1.0) * norm;
    c.a2 = (1.0 - kOverQ + kSquared) * norm;
    return c;
}

void LoudnessMeter::prepare (double sampleRate, int numChannels)
{
    if (! (sampleRate > 0.0))
        sampleRate = kReferenceRate;

    numChannels_ = std::clamp (numChannels, 1, kMaxChannels);

    shelf_ = bilinear (kShelfHz, kShelfQ, dbToGain (kShelfHighGainDb), dbToGain (kShelfMidGainDb), 1.0, sampleRate);
    highPass_ = bilinear (kHighPassHz, kHighPassQ, highPassGain(), 0.0, 0.0, sampleRate);

    subBlockLength_ = std::max (1, static_cast<int> (std::lround (kSubBlockSec * sampleRate)));
    subBlockScale_ = 1.0 / static_cast<double> (subBlockLength_);
    subBlocks_.assign (static_cast<size_t> (kShortTermSubBlocks), 0.0);

    binEnergy_.assign (static_cast<size_t> (histogramSize()), 0.0);
    binCount_.assign (static_cast<size_t> (histogramSize()), 0);

    // Interpolator: a Kaiser-windowed sinc with kTruePeakTaps taps per phase. The phase that
    // would land on the input samples is the samples themselves, so only the points between
    // them get a row. Row p estimates the signal (p + 1) / factor of a sample after the tap at
    // index kTruePeakTaps / 2 - 1, from the taps either side of that point.
    static_assert (kMaxTruePeakPhases == kBaseOversampling - 1);
    const int factor = sampleRate >= kQuadRateHz ? 1 : (sampleRate >= kDoubleRateHz ? kBaseOversampling / 2 : kBaseOversampling);
    numPhases_ = factor - 1;
    const double halfWidth = 0.5 * kTruePeakTaps;

    for (int p = 0; p < numPhases_; ++p)
    {
        const double fraction = static_cast<double> (p + 1) / static_cast<double> (factor);
        double taps[kTruePeakTaps];
        double sum = 0.0;
        for (int j = 0; j < kTruePeakTaps; ++j)
        {
            const double d = static_cast<double> (j - (kTruePeakTaps / 2 - 1)) - fraction;   // tap position seen from the point, in samples
            taps[j] = kaiser (d / halfWidth) * std::sin (kPi * d) / (kPi * d);
            sum += taps[j];
        }
        // Unity gain at DC for every phase, so a steady level is not read higher between samples.
        for (int j = 0; j < kTruePeakTaps; ++j)
            interpolator_[p][j] = static_cast<float> (taps[j] / sum);
    }

    reset();
}

void LoudnessMeter::reset()
{
    for (auto& c : channels_)
        c = Channel {};

    std::fill (subBlocks_.begin(), subBlocks_.end(), 0.0);
    subBlockFill_ = 0;
    subBlockPos_ = 0;
    subBlockCount_ = 0;

    std::fill (binEnergy_.begin(), binEnergy_.end(), 0.0);
    std::fill (binCount_.begin(), binCount_.end(), std::uint64_t { 0 });
    gatedEnergy_ = 0.0;
    gatedCount_ = 0;
    highestBin_ = -1;

    historyPos_ = 0;
    peak_ = 0.0f;

    momentary_ = kFloor;
    shortTerm_ = kFloor;
    integrated_ = kFloor;
}

void LoudnessMeter::process (const float* const* x, int numSamples) noexcept
{
    if (numChannels_ == 0)
        return;

    // Work in runs that end on a sub-block boundary. The boundaries sit at fixed positions in the
    // stream, so the readings do not depend on how the host splits the audio into blocks.
    for (int pos = 0; pos < numSamples;)
    {
        const int n = std::min (numSamples - pos, subBlockLength_ - subBlockFill_);

        for (int ch = 0; ch < numChannels_; ++ch)
        {
            measureLoudness (channels_[ch], x[ch] + pos, n);
            measureTruePeak (channels_[ch], x[ch] + pos, n);
        }

        historyPos_ = (historyPos_ + n) % kTruePeakTaps;
        subBlockFill_ += n;
        pos += n;

        if (subBlockFill_ == subBlockLength_)
            finishSubBlock();
    }
}

/** K-weights one channel and adds its energy to the sub-block being filled. */
void LoudnessMeter::measureLoudness (Channel& c, const float* x, int numSamples) noexcept
{
    const Biquad s = shelf_, h = highPass_;
    double s1 = c.shelfS1, s2 = c.shelfS2, h1 = c.highPassS1, h2 = c.highPassS2;
    double sum = c.sumSquares;

    for (int i = 0; i < numSamples; ++i)
    {
        const double in = static_cast<double> (x[i]);

        const double v = s.b0 * in + s1;
        s1 = s.b1 * in - s.a1 * v + s2;
        s2 = s.b2 * in - s.a2 * v;
        flushTogether (s1, s2);

        const double y = h.b0 * v + h1;
        h1 = h.b1 * v - h.a1 * y + h2;
        h2 = h.b2 * v - h.a2 * y;
        flushTogether (h1, h2);

        sum += y * y;
    }

    c.shelfS1 = s1;
    c.shelfS2 = s2;
    c.highPassS1 = h1;
    c.highPassS2 = h2;
    c.sumSquares = sum;
}

/** Raises peak_ to the largest magnitude of the samples and of the points interpolated between them. */
void LoudnessMeter::measureTruePeak (Channel& c, const float* x, int numSamples) noexcept
{
    // The comparisons are written so that a NaN never replaces the peak.
    float peak = peak_;

    if (numPhases_ == 0)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float a = std::abs (x[i]);
            if (a > peak) peak = a;
        }
    }
    else
    {
        int w = historyPos_;
        for (int i = 0; i < numSamples; ++i)
        {
            const float in = x[i];
            float a = std::abs (in);
            if (a > peak) peak = a;

            c.history[w] = in;
            c.history[w + kTruePeakTaps] = in;
            const float* newest = c.history + w + 1;    // the last kTruePeakTaps inputs, oldest first

            for (int p = 0; p < numPhases_; ++p)
            {
                const float* taps = interpolator_[p];
                float acc = 0.0f;
                for (int j = 0; j < kTruePeakTaps; ++j)
                    acc += taps[j] * newest[j];

                a = std::abs (acc);
                if (a > peak) peak = a;
            }

            w = w + 1 == kTruePeakTaps ? 0 : w + 1;
        }
    }

    peak_ = peak;
}

/** Called each time 100 ms of audio is complete: stores its energy and refreshes the readings. */
void LoudnessMeter::finishSubBlock() noexcept
{
    double energy = 0.0;
    for (int ch = 0; ch < numChannels_; ++ch)
    {
        energy += kChannelWeight[ch] * channels_[ch].sumSquares;
        channels_[ch].sumSquares = 0.0;
    }
    energy *= subBlockScale_;
    subBlockFill_ = 0;

    if (! std::isfinite (energy))
    {
        // A NaN or infinite input sample has poisoned the recursive filters. Restart them and
        // count this sub-block as silence, so that one bad sample cannot freeze the meter.
        for (auto& c : channels_)
            c.shelfS1 = c.shelfS2 = c.highPassS1 = c.highPassS2 = 0.0;
        energy = 0.0;
    }

    subBlocks_[static_cast<size_t> (subBlockPos_)] = energy;
    subBlockPos_ = subBlockPos_ + 1 == kShortTermSubBlocks ? 0 : subBlockPos_ + 1;
    subBlockCount_ = std::min (subBlockCount_ + 1, kShortTermSubBlocks);

    // The window means are summed afresh from the ring each time (30 terms, ten times a second),
    // always oldest first: no running sum that could drift, and the same rounding for any block split.
    const auto meanOfNewest = [this] (int count) noexcept
    {
        int i = subBlockPos_ - count;
        if (i < 0) i += kShortTermSubBlocks;

        double sum = 0.0;
        for (int k = 0; k < count; ++k)
        {
            sum += subBlocks_[static_cast<size_t> (i)];
            i = i + 1 == kShortTermSubBlocks ? 0 : i + 1;
        }
        return sum / static_cast<double> (count);
    };

    const auto reading = [] (double e) noexcept
    {
        return e > 0.0 ? std::max (kFloor, static_cast<float> (lufsOf (e))) : kFloor;
    };

    // A window is only reported once it is full; until then the reading stays at the floor.
    if (subBlockCount_ >= kMomentarySubBlocks)
    {
        const double e = meanOfNewest (kMomentarySubBlocks);
        momentary_ = reading (e);
        addGatingBlock (e);     // the momentary window is also the gating block that ends here
    }

    if (subBlockCount_ >= kShortTermSubBlocks)
        shortTerm_ = reading (meanOfNewest (kShortTermSubBlocks));
}

/** Adds one 400 ms gating block (channel-summed mean square) and recomputes the integrated loudness. */
void LoudnessMeter::addGatingBlock (double energy) noexcept
{
    if (! (energy > 0.0))
        return;

    const double lufs = lufsOf (energy);
    if (! (lufs > kAbsoluteGateLufs))
        return;

    const int numBins = static_cast<int> (binEnergy_.size());
    const int bin = binOf (lufs, numBins);
    binEnergy_[static_cast<size_t> (bin)] += energy;
    ++binCount_[static_cast<size_t> (bin)];
    gatedEnergy_ += energy;
    ++gatedCount_;
    highestBin_ = std::max (highestBin_, bin);

    // Relative gate: 10 LU below the loudness of everything that passed the absolute gate.
    const double threshold = lufsOf (gatedEnergy_ / static_cast<double> (gatedCount_)) + kRelativeGateLu;

    // Bins wholly above the threshold count, bins wholly below do not. The one bin the threshold
    // falls into cannot be split any more, so it is kept or dropped as a whole by its mean
    // loudness: exact when its blocks sit on one side, at most one bin width off otherwise.
    int first = 0;
    if (threshold > kAbsoluteGateLufs)
    {
        first = binOf (threshold, numBins);
        const double e = binEnergy_[static_cast<size_t> (first)];
        const double n = static_cast<double> (binCount_[static_cast<size_t> (first)]);
        if (! (n > 0.0 && lufsOf (e / n) > threshold))
            ++first;
    }

    double sum = 0.0;
    std::uint64_t count = 0;
    for (int b = first; b <= highestBin_; ++b)
    {
        sum += binEnergy_[static_cast<size_t> (b)];
        count += binCount_[static_cast<size_t> (b)];
    }

    integrated_ = count > 0 ? std::max (kFloor, static_cast<float> (lufsOf (sum / static_cast<double> (count)))) : kFloor;
}

float LoudnessMeter::momentaryLufs() const noexcept { return momentary_; }
float LoudnessMeter::shortTermLufs() const noexcept { return shortTerm_; }
float LoudnessMeter::integratedLufs() const noexcept { return integrated_; }

float LoudnessMeter::maxTruePeakDb() const noexcept
{
    // An infinite sample reads as the largest finite value, so the reading itself is always finite.
    const float peak = std::min (peak_, std::numeric_limits<float>::max());
    return peak > 0.0f ? std::max (kFloor, 20.0f * std::log10 (peak)) : kFloor;
}

} // namespace lufsmaxx
