// Tests for lufsmaxx::LoudnessMeter.
//
// Expected values never come from the meter itself. They come from
//   - the formulas and the published 48 kHz coefficient tables of ITU-R BS.1770-4,
//   - closed forms for known signals (sines, DC, impulses),
//   - the slow reference meter in this file: the standard written out literally (every gating
//     block summed sample by sample, two-pass gating over the full list of blocks).

#include "TestUtil.h"
#include "lufsmaxx/Loudness.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

namespace lufsmaxx {

/** Friend of LoudnessMeter: lets the tests read what has no public getter. */
struct LoudnessMeterTestAccess
{
    static std::array<double, 5> shelf (const LoudnessMeter& m) { return { m.shelf_.b0, m.shelf_.b1, m.shelf_.b2, m.shelf_.a1, m.shelf_.a2 }; }
    static std::array<double, 5> highPass (const LoudnessMeter& m) { return { m.highPass_.b0, m.highPass_.b1, m.highPass_.b2, m.highPass_.a1, m.highPass_.a2 }; }

    static double largestFilterState (const LoudnessMeter& m)
    {
        double v = 0.0;
        for (const auto& c : m.channels_)
            v = std::max ({ v, std::abs (c.shelfS1), std::abs (c.shelfS2), std::abs (c.highPassS1), std::abs (c.highPassS2) });
        return v;
    }

    /** Largest energy still held: the sub-block being filled and the 3 s ring. */
    static double largestStoredEnergy (const LoudnessMeter& m)
    {
        double v = 0.0;
        for (const auto& c : m.channels_) v = std::max (v, std::abs (c.sumSquares));
        for (double e : m.subBlocks_) v = std::max (v, std::abs (e));
        return v;
    }

    static std::uint64_t gatedBlocks (const LoudnessMeter& m) { return m.gatedCount_; }
    static int interpolatedPhases (const LoudnessMeter& m) { return m.numPhases_; }
    static int tapsPerPhase() { return LoudnessMeter::kTruePeakTaps; }
    static std::vector<double> phaseTaps (const LoudnessMeter& m, int p)
    {
        return std::vector<double> (m.interpolator_[p], m.interpolator_[p] + LoudnessMeter::kTruePeakTaps);
    }

    /** Everything the meter carries from one call to the next, for bit-exact comparisons. */
    static std::vector<double> state (const LoudnessMeter& m)
    {
        std::vector<double> s;
        for (const auto& c : m.channels_)
        {
            s.insert (s.end(), { c.shelfS1, c.shelfS2, c.highPassS1, c.highPassS2, c.sumSquares });
            for (float h : c.history) s.push_back (static_cast<double> (h));
        }
        s.insert (s.end(), m.subBlocks_.begin(), m.subBlocks_.end());
        s.insert (s.end(), m.binEnergy_.begin(), m.binEnergy_.end());
        for (std::uint64_t n : m.binCount_) s.push_back (static_cast<double> (n));
        s.insert (s.end(), { static_cast<double> (m.subBlockFill_), static_cast<double> (m.subBlockPos_), static_cast<double> (m.subBlockCount_),
                             m.gatedEnergy_, static_cast<double> (m.gatedCount_), static_cast<double> (m.highestBin_),
                             static_cast<double> (m.historyPos_), static_cast<double> (m.peak_),
                             static_cast<double> (m.momentary_), static_cast<double> (m.shortTerm_), static_cast<double> (m.integrated_) });
        return s;
    }
};

} // namespace lufsmaxx

namespace {

using lufsmaxx::LoudnessMeter;
using Access = lufsmaxx::LoudnessMeterTestAccess;
using Audio = std::vector<std::vector<float>>;     // [channel][sample]

constexpr double kPi = 3.14159265358979323846;
const double kRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };

// ------------------------------------------------------------------------------------------------
// The standard's numbers
// ------------------------------------------------------------------------------------------------

constexpr double kOffset = -0.691;          // LUFS = -0.691 + 10 log10 (sum of channel mean squares)
constexpr double kAbsoluteGate = -70.0;     // LUFS
constexpr double kRelativeGate = -10.0;     // LU below the mean of the blocks above the absolute gate
constexpr double kBlockSec = 0.4;           // gating block and momentary window
constexpr double kStepSec = 0.1;            // 75 % overlap
constexpr double kShortTermSec = 3.0;
constexpr double kFloor = -100.0;           // what the meter reports for "nothing"

struct Coefs { double b0, b1, b2, a1, a2; };

// ITU-R BS.1770-4, tables 1 and 2: the two K-weighting stages at 48 kHz.
constexpr Coefs kTableShelf { 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585 };
constexpr Coefs kTableHighPass { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 };
constexpr double kTableRate = 48000.0;

/** Analogue second-order section (gHigh s^2 + gMid s/q + gLow) / (s^2 + s/q + 1), s = j f / hz. */
struct Prototype { double hz, q, gHigh, gMid, gLow; };

/** Undoes the bilinear transform: the analogue section that a biquad at rate fs stands for. */
Prototype prototypeOf (const Coefs& c, double fs)
{
    const double den = 1.0 - c.a1 + c.a2;
    const double kSquared = (1.0 + c.a1 + c.a2) / den;      // tan^2 (pi hz / fs)
    const double kOverQ = 2.0 * (1.0 - c.a2) / den;
    const double k = std::sqrt (kSquared);

    Prototype p;
    p.hz = fs / kPi * std::atan (k);
    p.q = k / kOverQ;
    p.gHigh = (c.b0 - c.b1 + c.b2) / den;
    p.gMid = (c.b0 - c.b2) / (1.0 - c.a2);
    p.gLow = (c.b0 + c.b1 + c.b2) / (1.0 + c.a1 + c.a2);
    return p;
}

/** Bilinear transform with pre-warping at the section's own corner frequency. */
Coefs digitalOf (const Prototype& p, double fs)
{
    const double k = std::tan (kPi * p.hz / fs);
    const double a0 = 1.0 + k / p.q + k * k;
    return { (p.gHigh + p.gMid * k / p.q + p.gLow * k * k) / a0,
             2.0 * (p.gLow * k * k - p.gHigh) / a0,
             (p.gHigh - p.gMid * k / p.q + p.gLow * k * k) / a0,
             2.0 * (k * k - 1.0) / a0,
             (1.0 - k / p.q + k * k) / a0 };
}

std::complex<double> response (const Prototype& p, double f)
{
    const std::complex<double> s (0.0, f / p.hz);
    return (p.gHigh * s * s + p.gMid * s / p.q + p.gLow) / (s * s + s / p.q + 1.0);
}

std::complex<double> response (const Coefs& c, double f, double fs)
{
    const std::complex<double> z1 = std::polar (1.0, -2.0 * kPi * f / fs);
    return (c.b0 + c.b1 * z1 + c.b2 * z1 * z1) / (1.0 + c.a1 * z1 + c.a2 * z1 * z1);
}

double db (double magnitude) { return 20.0 * std::log10 (magnitude); }

/** K-weighting gain of the analogue filters behind the published table. */
double analogueGainDb (double f)
{
    return db (std::abs (response (prototypeOf (kTableShelf, kTableRate), f) * response (prototypeOf (kTableHighPass, kTableRate), f)));
}

/** K-weighting gain the standard implies at frequency f for a meter running at rate fs.
    At 48 kHz that is the published filters. At other rates it is the same analogue filters with
    the frequency axis bent the way a pre-warped bilinear transform bends it: the digital filter
    at f does what the analogue one does at hz * tan (pi f / fs) / tan (pi hz / fs). */
double kGainDb (double f, double fs)
{
    if (fs == kTableRate)
        return db (std::abs (response (kTableShelf, f, fs) * response (kTableHighPass, f, fs)));

    const Prototype shelf = prototypeOf (kTableShelf, kTableRate);
    const Prototype highPass = prototypeOf (kTableHighPass, kTableRate);
    const auto bent = [f, fs] (const Prototype& p) { return p.hz * std::tan (kPi * f / fs) / std::tan (kPi * p.hz / fs); };
    return db (std::abs (response (shelf, bent (shelf)) * response (highPass, bent (highPass))));
}

/** Loudness of a steady sine of peak amplitude amp, present in activeChannels channels. */
double toneLufs (double amp, int activeChannels, double f, double fs)
{
    return kOffset + 10.0 * std::log10 (activeChannels * amp * amp / 2.0) + kGainDb (f, fs);
}

double lufsOf (double energy) { return energy > 0.0 ? std::max (kFloor, kOffset + 10.0 * std::log10 (energy)) : kFloor; }

int stepSamples (double fs) { return static_cast<int> (std::lround (kStepSec * fs)); }

// ------------------------------------------------------------------------------------------------
// Slow reference meter
// ------------------------------------------------------------------------------------------------

Coefs referenceShelf (double fs) { return fs == kTableRate ? kTableShelf : digitalOf (prototypeOf (kTableShelf, kTableRate), fs); }
Coefs referenceHighPass (double fs) { return fs == kTableRate ? kTableHighPass : digitalOf (prototypeOf (kTableHighPass, kTableRate), fs); }

/** K-weighted, squared and summed over channels, one value per sample. Direct form I in long
    double: a different structure and precision from the meter's filters. */
std::vector<double> weightedSquares (const Audio& a, double fs)
{
    const Coefs s = referenceShelf (fs), h = referenceHighPass (fs);
    std::vector<double> sq (a[0].size(), 0.0);

    for (const auto& x : a)
    {
        long double x1 = 0, x2 = 0, v1 = 0, v2 = 0, y1 = 0, y2 = 0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            const long double in = x[i];
            const long double v = s.b0 * in + s.b1 * x1 + s.b2 * x2 - s.a1 * v1 - s.a2 * v2;
            const long double y = h.b0 * v + h.b1 * v1 + h.b2 * v2 - h.a1 * y1 - h.a2 * y2;
            x2 = x1; x1 = in;
            v2 = v1; v1 = v;
            y2 = y1; y1 = y;
            sq[i] += static_cast<double> (y * y);
        }
    }
    return sq;
}

struct Reference
{
    double momentary = kFloor, shortTerm = kFloor, integrated = kFloor;
    std::uint64_t blocksAboveAbsoluteGate = 0;
};

/** What a BS.1770-4 meter shows after the first numSamples samples. */
Reference referenceAt (const std::vector<double>& sq, double fs, int numSamples)
{
    const int step = stepSamples (fs);
    const int block = static_cast<int> (std::lround (kBlockSec / kStepSec)) * step;
    const int window = static_cast<int> (std::lround (kShortTermSec / kStepSec)) * step;
    const int end = numSamples / step * step;      // readings refresh every 100 ms

    const auto mean = [&sq] (int from, int count)
    {
        long double sum = 0;
        for (int i = from; i < from + count; ++i) sum += sq[static_cast<size_t> (i)];
        return static_cast<double> (sum / count);
    };

    Reference r;
    if (end >= block) r.momentary = lufsOf (mean (end - block, block));
    if (end >= window) r.shortTerm = lufsOf (mean (end - window, window));

    // Gating, as written in the standard: all 400 ms blocks at 100 ms steps, absolute gate,
    // then the relative gate from the mean of the survivors, then the mean of what is left.
    std::vector<double> blocks;
    for (int start = 0; start + block <= end; start += step)
    {
        const double z = mean (start, block);
        if (z > 0.0 && kOffset + 10.0 * std::log10 (z) > kAbsoluteGate)
            blocks.push_back (z);
    }
    r.blocksAboveAbsoluteGate = blocks.size();
    if (blocks.empty())
        return r;

    long double sum = 0;
    for (double z : blocks) sum += z;
    const double relative = kOffset + 10.0 * std::log10 (static_cast<double> (sum / blocks.size())) + kRelativeGate;

    long double gatedSum = 0;
    int gatedCount = 0;
    for (double z : blocks)
        if (kOffset + 10.0 * std::log10 (z) > relative) { gatedSum += z; ++gatedCount; }

    if (gatedCount > 0)
        r.integrated = lufsOf (static_cast<double> (gatedSum / gatedCount));
    return r;
}

// ------------------------------------------------------------------------------------------------
// Helpers
// ------------------------------------------------------------------------------------------------

int length (const Audio& a) { return static_cast<int> (a[0].size()); }

/** Feeds samples [from, from + count) in blocks that do not line up with the meter's 100 ms grid. */
void feed (LoudnessMeter& m, const Audio& a, int from, int count, int blockSize = 1000)
{
    for (int pos = from; pos < from + count;)
    {
        const int n = std::min (blockSize, from + count - pos);
        const float* ptr[2] = { a[0].data() + pos, a.size() > 1 ? a[1].data() + pos : nullptr };
        m.process (ptr, n);
        pos += n;
    }
}

void feedAll (LoudnessMeter& m, const Audio& a) { feed (m, a, 0, length (a)); }

/** The same sine in every channel. */
Audio tone (int n, double f, double fs, double amp, int channels, double phase = 0.0)
{
    return Audio (static_cast<size_t> (channels), testutil::sine (n, f, fs, static_cast<float> (amp), phase));
}

/** A phase-continuous sine whose level changes from segment to segment: { seconds, peak amplitude }. */
Audio steppedTone (const std::vector<std::pair<double, double>>& segments, double f, double fs, int channels)
{
    std::vector<float> x;
    for (const auto& [seconds, amp] : segments)
    {
        const int n = static_cast<int> (std::lround (seconds * fs));
        for (int i = 0; i < n; ++i)
            x.push_back (static_cast<float> (amp * std::sin (2.0 * kPi * f * static_cast<double> (x.size()) / fs)));
    }
    return Audio (static_cast<size_t> (channels), x);
}

std::array<float, 4> readings (const LoudnessMeter& m)
{
    return { m.momentaryLufs(), m.shortTermLufs(), m.integratedLufs(), m.maxTruePeakDb() };
}

bool allFinite (const LoudnessMeter& m)
{
    for (float v : readings (m))
        if (! std::isfinite (v)) return false;
    return true;
}

// ------------------------------------------------------------------------------------------------
// K-weighting
// ------------------------------------------------------------------------------------------------

void testCoefficients()
{
    // The test's own derivation first: undoing the bilinear transform on the published table
    // must give the analogue filters the design names.
    const Prototype shelf = prototypeOf (kTableShelf, kTableRate);
    CHECK_NEAR (shelf.hz, 1681.974450955533, 1e-6);
    CHECK_NEAR (shelf.q, 0.7071752369554196, 1e-9);
    CHECK_NEAR (db (shelf.gHigh), 3.999843853973347, 1e-9);
    CHECK_NEAR (shelf.gLow, 1.0, 1e-9);
    const Prototype highPass = prototypeOf (kTableHighPass, kTableRate);
    CHECK_NEAR (highPass.hz, 38.13547087602444, 1e-6);
    CHECK_NEAR (highPass.q, 0.5003270373238773, 1e-6);
    CHECK_NEAR (highPass.gMid, 0.0, 1e-12);
    CHECK_NEAR (highPass.gLow, 0.0, 1e-12);

    // At 48 kHz the meter's coefficients are the published ones.
    {
        LoudnessMeter m;
        m.prepare (kTableRate, 2);
        const auto s = Access::shelf (m);
        const auto h = Access::highPass (m);
        const double tableS[5] = { kTableShelf.b0, kTableShelf.b1, kTableShelf.b2, kTableShelf.a1, kTableShelf.a2 };
        const double tableH[5] = { kTableHighPass.b0, kTableHighPass.b1, kTableHighPass.b2, kTableHighPass.a1, kTableHighPass.a2 };
        for (size_t i = 0; i < 5; ++i)
        {
            CHECK_NEAR (s[i], tableS[i], 1e-6);     // the requirement
            CHECK_NEAR (h[i], tableH[i], 1e-6);
            CHECK_NEAR (s[i], tableS[i], 1e-12);    // what the published digits allow
            CHECK_NEAR (h[i], tableH[i], 1e-12);
        }
    }

    for (double fs : kRates)
    {
        LoudnessMeter m;
        m.prepare (fs, 1);
        const auto s = Access::shelf (m);
        const auto h = Access::highPass (m);
        const Coefs meterShelf { s[0], s[1], s[2], s[3], s[4] };
        const Coefs meterHighPass { h[0], h[1], h[2], h[3], h[4] };

        // Stable: both poles inside the unit circle.
        CHECK (std::abs (s[4]) < 1.0 && std::abs (s[3]) < 1.0 + s[4]);
        CHECK (std::abs (h[4]) < 1.0 && std::abs (h[3]) < 1.0 + h[4]);

        // The high-pass removes DC exactly, so a constant input leaves no energy behind.
        CHECK (h[0] + h[1] + h[2] == 0.0);

        // The filters have the response the standard implies at this rate, all the way up.
        for (double f : { 10.0, 38.0, 100.0, 997.0, 1682.0, 5000.0, 10000.0, 20000.0 })
        {
            const double meterDb = db (std::abs (response (meterShelf, f, fs) * response (meterHighPass, f, fs)));
            CHECK_NEAR (meterDb, kGainDb (f, fs), 1e-6);

            // The reference meter's own filters are checked the same way, so that a mistake in
            // the test's transform cannot hide behind a matching mistake in the meter.
            const double referenceDb = db (std::abs (response (referenceShelf (fs), f, fs) * response (referenceHighPass (fs), f, fs)));
            CHECK_NEAR (referenceDb, kGainDb (f, fs), 1e-6);
        }
    }
}

/** Measures the K-weighting gain through the public interface: a sine with a whole number of
    cycles per 100 ms has a mean square of exactly amp^2 / 2, so the momentary reading gives the
    filter gain directly. */
void testKWeightingMagnitude()
{
    const double amp = 0.5;
    for (double fs : kRates)
    {
        for (double f : { 100.0, 1000.0, 10000.0 })
        {
            LoudnessMeter m;
            m.prepare (fs, 1);
            feedAll (m, tone (static_cast<int> (fs), f, fs, amp, 1));

            const double measured = m.momentaryLufs() - kOffset - 10.0 * std::log10 (amp * amp / 2.0);
            CHECK_NEAR (measured, kGainDb (f, fs), 1e-3);
            CHECK_NEAR (measured, analogueGainDb (f), 0.01);     // the analogue prototype itself, no frequency bending
        }
    }

    // Landmarks of the curve, from the analogue prototype: about -1.1 dB at 100 Hz,
    // +0.7 dB at 1 kHz and the full shelf of +4 dB at 10 kHz.
    CHECK_NEAR (analogueGainDb (100.0), -1.13, 0.01);
    CHECK_NEAR (analogueGainDb (1000.0), 0.70, 0.01);
    CHECK_NEAR (analogueGainDb (10000.0), 4.04, 0.01);
}

// ------------------------------------------------------------------------------------------------
// Loudness of steady tones
// ------------------------------------------------------------------------------------------------

void testTone997()
{
    const double f = 997.0;
    const double amp = std::pow (10.0, -23.0 / 20.0);

    // The expectation chain itself: -23 dBFS in both channels at 997 Hz is -23.0 LUFS, and a
    // full-scale sine in one channel is -3.01 LUFS. Both are stated by the standard.
    CHECK_NEAR (toneLufs (amp, 2, f, kTableRate), -23.0, 0.005);
    CHECK_NEAR (toneLufs (1.0, 1, f, kTableRate), -3.01, 0.005);

    for (double fs : kRates)
    {
        const int n = static_cast<int> (5.0 * fs);

        // Both channels.
        const double expectedStereo = toneLufs (amp, 2, f, fs);
        LoudnessMeter stereo;
        stereo.prepare (fs, 2);
        feedAll (stereo, tone (n, f, fs, amp, 2));
        CHECK_NEAR (stereo.momentaryLufs(), expectedStereo, 0.1);
        CHECK_NEAR (stereo.shortTermLufs(), expectedStereo, 0.1);
        CHECK_NEAR (stereo.integratedLufs(), expectedStereo, 0.1);
        // 997 Hz does not fit the windows in whole cycles, which costs under 0.002 LU.
        CHECK_NEAR (stereo.momentaryLufs(), expectedStereo, 0.005);
        CHECK_NEAR (stereo.shortTermLufs(), expectedStereo, 0.005);
        CHECK_NEAR (stereo.integratedLufs(), expectedStereo, 0.005);
        CHECK_NEAR (expectedStereo, -23.0, 0.01);       // every rate reads the same

        // One channel only: half the energy.
        const double expectedSingle = expectedStereo - 10.0 * std::log10 (2.0);
        Audio oneSided = tone (n, f, fs, amp, 2);
        std::fill (oneSided[1].begin(), oneSided[1].end(), 0.0f);
        LoudnessMeter single;
        single.prepare (fs, 2);
        feedAll (single, oneSided);
        CHECK_NEAR (single.momentaryLufs(), expectedSingle, 0.1);
        CHECK_NEAR (single.shortTermLufs(), expectedSingle, 0.1);
        CHECK_NEAR (single.integratedLufs(), expectedSingle, 0.1);
        CHECK_NEAR (stereo.integratedLufs() - single.integratedLufs(), 3.01, 0.005);
        CHECK_NEAR (stereo.momentaryLufs() - single.momentaryLufs(), 3.01, 0.005);
        CHECK_NEAR (stereo.shortTermLufs() - single.shortTermLufs(), 3.01, 0.005);

        // The left and right weights are equal: the other side alone reads the same.
        std::swap (oneSided[0], oneSided[1]);
        LoudnessMeter otherSide;
        otherSide.prepare (fs, 2);
        feedAll (otherSide, oneSided);
        CHECK_NEAR (otherSide.integratedLufs(), expectedSingle, 0.005);

        // A mono meter.
        LoudnessMeter mono;
        mono.prepare (fs, 1);
        feedAll (mono, tone (n, f, fs, amp, 1));
        CHECK_NEAR (mono.momentaryLufs(), expectedSingle, 0.005);
        CHECK_NEAR (mono.shortTermLufs(), expectedSingle, 0.005);
        CHECK_NEAR (mono.integratedLufs(), expectedSingle, 0.005);

        // Full scale in one channel: the standard's -3.01 LUFS.
        LoudnessMeter fullScale;
        fullScale.prepare (fs, 1);
        feedAll (fullScale, tone (static_cast<int> (fs), f, fs, 1.0, 1));
        CHECK_NEAR (fullScale.momentaryLufs(), -3.01, 0.01);
    }
}

// ------------------------------------------------------------------------------------------------
// Window lengths and timing (the meter's equivalent of a latency test)
// ------------------------------------------------------------------------------------------------

void testWindowTiming()
{
    // A quiet tone (-45 LUFS): when it stops, what the filters still ring out is then far below
    // the absolute gate, so the count of gating blocks is known exactly.
    const double f = 997.0, amp = 0.1 * std::pow (10.0, -25.0 / 20.0);

    for (double fs : kRates)
    {
        const int step = stepSamples (fs);
        const int toneLength = 50 * step;       // 5 s of tone, then silence
        Audio a = tone (toneLength, f, fs, amp, 2);
        for (auto& x : a) x.resize (static_cast<size_t> (toneLength + 40 * step), 0.0f);
        const auto sq = weightedSquares (a, fs);
        const double steady = toneLufs (amp, 2, f, fs);

        LoudnessMeter m;
        m.prepare (fs, 2);
        int fed = 0;
        const auto feedTo = [&] (int target) { feed (m, a, fed, target - fed, 777); fed = target; };

        // One sample short of 400 ms: nothing to report yet.
        feedTo (4 * step - 1);
        CHECK (m.momentaryLufs() == -100.0f);
        CHECK (m.shortTermLufs() == -100.0f);
        CHECK (m.integratedLufs() == -100.0f);
        CHECK (Access::gatedBlocks (m) == 0);

        // Exactly 400 ms: the first momentary value and the first gating block.
        feedTo (4 * step);
        CHECK_NEAR (m.momentaryLufs(), referenceAt (sq, fs, fed).momentary, 1e-4);
        CHECK_NEAR (m.momentaryLufs(), steady, 0.05);       // the onset costs a little
        CHECK_NEAR (m.integratedLufs(), referenceAt (sq, fs, fed).integrated, 1e-4);
        CHECK (Access::gatedBlocks (m) == 1);
        CHECK (m.shortTermLufs() == -100.0f);

        // A new gating block every 100 ms (75 % overlap), not before.
        feedTo (5 * step - 1);
        CHECK (Access::gatedBlocks (m) == 1);
        feedTo (5 * step);
        CHECK (Access::gatedBlocks (m) == 2);

        // Short-term needs 3 s.
        feedTo (30 * step - 1);
        CHECK (m.shortTermLufs() == -100.0f);
        feedTo (30 * step);
        CHECK_NEAR (m.shortTermLufs(), referenceAt (sq, fs, fed).shortTerm, 1e-4);
        CHECK_NEAR (m.shortTermLufs(), steady, 0.01);
        CHECK (Access::gatedBlocks (m) == 27);

        feedTo (toneLength);
        const double momentaryFull = m.momentaryLufs(), shortTermFull = m.shortTermLufs();
        CHECK_NEAR (momentaryFull, steady, 0.005);
        CHECK_NEAR (shortTermFull, steady, 0.005);
        CHECK (Access::gatedBlocks (m) == 47);

        // The tone stops. The momentary window holds 4 sub-blocks, so with k of them silent it
        // drops by 10 log10 ((4 - k) / 4); the fifth leaves only the filters' tail.
        for (int k = 1; k <= 3; ++k)
        {
            feedTo (toneLength + k * step);
            CHECK_NEAR (m.momentaryLufs() - momentaryFull, 10.0 * std::log10 ((4.0 - k) / 4.0), 0.01);
            CHECK_NEAR (m.momentaryLufs(), referenceAt (sq, fs, fed).momentary, 1e-4);
        }
        feedTo (toneLength + 5 * step);
        CHECK (m.momentaryLufs() == -100.0f);

        // Short-term holds 30: after 1 s of silence 20 are left.
        feedTo (toneLength + 10 * step);
        CHECK_NEAR (m.shortTermLufs() - shortTermFull, 10.0 * std::log10 (20.0 / 30.0), 0.01);
        CHECK_NEAR (m.shortTermLufs(), referenceAt (sq, fs, fed).shortTerm, 1e-4);
        feedTo (toneLength + 29 * step);
        CHECK_NEAR (m.shortTermLufs() - shortTermFull, 10.0 * std::log10 (1.0 / 30.0), 0.01);
        feedTo (toneLength + 31 * step);
        CHECK (m.shortTermLufs() == -100.0f);

        // Silence adds no gating blocks beyond the three that straddle the end of the tone.
        feedTo (length (a));
        const Reference end = referenceAt (sq, fs, fed);
        CHECK (Access::gatedBlocks (m) == end.blocksAboveAbsoluteGate);
        CHECK (Access::gatedBlocks (m) == 50);
        CHECK_NEAR (m.integratedLufs(), end.integrated, 1e-4);
    }
}

// ------------------------------------------------------------------------------------------------
// Gating
// ------------------------------------------------------------------------------------------------

/** Runs a level sequence through the meter and the reference; returns the meter's integrated value. */
double integratedOf (const std::vector<std::pair<double, double>>& segments, double fs, int channels)
{
    const Audio a = steppedTone (segments, 997.0, fs, channels);
    LoudnessMeter m;
    m.prepare (fs, channels);
    feedAll (m, a);

    const Reference r = referenceAt (weightedSquares (a, fs), fs, length (a));
    CHECK_NEAR (m.integratedLufs(), r.integrated, 1e-3);
    CHECK_NEAR (m.momentaryLufs(), r.momentary, 1e-4);
    CHECK_NEAR (m.shortTermLufs(), r.shortTerm, 1e-4);
    CHECK (Access::gatedBlocks (m) == r.blocksAboveAbsoluteGate);
    return m.integratedLufs();
}

void testGating()
{
    const double fs = 48000.0, f = 997.0;
    const double loud = std::pow (10.0, -23.0 / 20.0);
    const double loudLufs = toneLufs (loud, 2, f, fs);
    const auto below = [loud] (double lu) { return loud * std::pow (10.0, -lu / 20.0); };

    // Where the relative gate sits for a quiet / loud / quiet sequence, by the standard's formula:
    // 10 LU under the mean of all blocks above the absolute gate, relative to the loud tone.
    const auto gateBelowLoud = [] (double quietSec, double loudSec, double quietLu)
    {
        const double meanEnergy = (loudSec + quietSec * std::pow (10.0, -quietLu / 10.0)) / (loudSec + quietSec);
        return -(10.0 * std::log10 (meanEnergy) + kRelativeGate);
    };

    // 1. A quiet passage far enough down is removed: 20 s at -20 LU, 20 s loud, 20 s at -20 LU.
    //    The gate sits 14.7 LU under the loud tone, the quiet parts are 20 LU under it.
    CHECK (gateBelowLoud (40.0, 20.0, 20.0) < 20.0);
    CHECK_NEAR (integratedOf ({ { 20.0, below (20.0) }, { 20.0, loud }, { 20.0, below (20.0) } }, fs, 2), loudLufs, 0.1);

    // 2. The programme of EBU Tech 3341 test 3: 10 s at -13 LU, 60 s loud, 10 s at -13 LU.
    //    The loud part dominates the mean, the gate sits 11.2 LU down and removes the quiet parts.
    CHECK (gateBelowLoud (20.0, 60.0, 13.0) < 13.0);
    CHECK_NEAR (integratedOf ({ { 10.0, below (13.0) }, { 60.0, loud }, { 10.0, below (13.0) } }, fs, 2), loudLufs, 0.1);

    // 3. The same 13 LU step with 20 s / 20 s / 20 s. Now the quiet parts pull the mean down far
    //    enough that the gate lands 14.4 LU under the loud tone, below the quiet parts, so by the
    //    standard they stay in and the result is the energy mean of everything: 4.36 LU lower.
    CHECK (gateBelowLoud (40.0, 20.0, 13.0) > 13.0);
    const double ungatedMean = 10.0 * std::log10 ((20.0 + 40.0 * std::pow (10.0, -1.3)) / 60.0);
    CHECK_NEAR (ungatedMean, -4.36, 0.01);
    CHECK_NEAR (integratedOf ({ { 20.0, below (13.0) }, { 20.0, loud }, { 20.0, below (13.0) } }, fs, 2), loudLufs + ungatedMean, 0.1);

    // 4. The gate is 10 LU under the ungated mean, not 9 and not 11: with equal halves of loud
    //    and quiet it sits 12.8 LU under the loud tone, so a quiet half 12.5 LU down stays in
    //    and one 13.2 LU down is removed.
    CHECK (gateBelowLoud (30.0, 30.0, 12.5) > 12.5);
    CHECK (gateBelowLoud (30.0, 30.0, 13.2) < 13.2);
    const double kept = 10.0 * std::log10 ((1.0 + std::pow (10.0, -1.25)) / 2.0);
    CHECK_NEAR (integratedOf ({ { 30.0, loud }, { 30.0, below (12.5) } }, fs, 1), loudLufs - 3.01 + kept, 0.1);
    CHECK_NEAR (integratedOf ({ { 30.0, loud }, { 30.0, below (13.2) } }, fs, 1), loudLufs - 3.01, 0.1);

    // 5. Absolute gate at -70 LUFS: a tone just under it never registers, one just over it does.
    {
        const auto ampFor = [&] (double lufs) { return loud * std::pow (10.0, (lufs - loudLufs) / 20.0); };
        const Audio under = tone (static_cast<int> (10.0 * fs), f, fs, ampFor (-70.3), 2);
        LoudnessMeter m;
        m.prepare (fs, 2);
        feedAll (m, under);
        CHECK_NEAR (m.momentaryLufs(), -70.3, 0.01);
        CHECK_NEAR (m.shortTermLufs(), -70.3, 0.01);
        CHECK (m.integratedLufs() == -100.0f);
        CHECK (Access::gatedBlocks (m) == 0);

        CHECK_NEAR (integratedOf ({ { 10.0, ampFor (-69.7) } }, fs, 2), -69.7, 0.01);

        // 10 s loud, then 30 s at -75 LUFS: the tail is cut by the absolute gate alone.
        CHECK_NEAR (integratedOf ({ { 10.0, loud }, { 30.0, ampFor (-75.0) } }, fs, 2), loudLufs, 0.1);
    }

    // 6. 10 s of signal, then 60 s of silence: the integrated value stays.
    {
        Audio a = tone (static_cast<int> (10.0 * fs), f, fs, loud, 2);
        const int signalEnd = length (a);
        for (auto& x : a) x.resize (static_cast<size_t> (70.0 * fs), 0.0f);

        LoudnessMeter m;
        m.prepare (fs, 2);
        feed (m, a, 0, signalEnd);
        const float atSignalEnd = m.integratedLufs();
        CHECK_NEAR (atSignalEnd, loudLufs, 0.005);
        CHECK (Access::gatedBlocks (m) == 97);      // 100 sub-blocks make 97 overlapping blocks

        feed (m, a, signalEnd, static_cast<int> (fs));
        const float oneSecondLater = m.integratedLufs();
        feed (m, a, signalEnd + static_cast<int> (fs), length (a) - signalEnd - static_cast<int> (fs));

        CHECK_NEAR (m.integratedLufs(), loudLufs, 0.1);
        CHECK (m.integratedLufs() == oneSecondLater);       // an hour of silence would not move it
        // The only change is the three blocks that straddle the end (3/4, 1/2 and 1/4 full).
        CHECK_NEAR (m.integratedLufs() - atSignalEnd, 10.0 * std::log10 ((97.0 + 1.5) / 100.0), 0.002);
        // (The block after those holds only the filters' ringing. At this level it is close to
        // the absolute gate, and either way far under the relative one, so the count is left to
        // the reference.)
        const Reference r = referenceAt (weightedSquares (a, fs), fs, length (a));
        CHECK (Access::gatedBlocks (m) == r.blocksAboveAbsoluteGate);
        CHECK_NEAR (m.integratedLufs(), r.integrated, 1e-4);
        CHECK (m.momentaryLufs() == -100.0f);
        CHECK (m.shortTermLufs() == -100.0f);
    }

    // 7. Programme-like material: noise bursts of random length and level in both channels,
    //    spread over 60 dB. This is where binning the blocks could differ from the literal
    //    two-pass gating of the reference, which keeps every block.
    for (double rate : { 44100.0, 48000.0 })
    {
        std::mt19937 rng (rate == 48000.0 ? 21u : 22u);
        std::uniform_real_distribution<double> levelDb (-66.0, -6.0), seconds (0.2, 2.5);
        Audio a (2);
        const size_t total = static_cast<size_t> (60.0 * rate);
        a[0] = testutil::noise (static_cast<int> (total), 31);
        a[1] = testutil::noise (static_cast<int> (total), 32);
        for (size_t pos = 0; pos < total;)
        {
            const size_t n = std::min (total - pos, static_cast<size_t> (seconds (rng) * rate));
            const float gain = static_cast<float> (std::pow (10.0, levelDb (rng) / 20.0));
            for (size_t i = pos; i < pos + n; ++i) { a[0][i] *= gain; a[1][i] *= gain * 0.7f; }
            pos += n;
        }

        LoudnessMeter m;
        m.prepare (rate, 2);
        feedAll (m, a);
        const Reference r = referenceAt (weightedSquares (a, rate), rate, length (a));
        CHECK (r.integrated > -60.0 && r.integrated < 0.0);
        CHECK_NEAR (m.integratedLufs(), r.integrated, 0.05);
        CHECK_NEAR (m.momentaryLufs(), r.momentary, 1e-4);
        CHECK_NEAR (m.shortTermLufs(), r.shortTerm, 1e-4);
        CHECK (Access::gatedBlocks (m) == r.blocksAboveAbsoluteGate);
    }
}

// ------------------------------------------------------------------------------------------------
// True peak
// ------------------------------------------------------------------------------------------------

/** Oversampling factor the design asks for at each rate. */
int expectedOversampling (double fs) { return fs >= 176400.0 ? 1 : (fs >= 88200.0 ? 2 : 4); }

/** Fades the first and last 20 ms. A test signal that simply starts is a step, and a step
    overshoots between the samples once it is band-limited: a true-peak meter rightly shows that
    (see the step test below), so signals with a known steady peak are faded in and out. */
Audio faded (Audio a, double fs)
{
    const int fade = static_cast<int> (0.02 * fs);
    for (auto& x : a)
    {
        for (int i = 0; i < fade; ++i)
        {
            const float g = static_cast<float> (0.5 - 0.5 * std::cos (kPi * i / fade));
            x[static_cast<size_t> (i)] *= g;
            x[x.size() - 1 - static_cast<size_t> (i)] *= g;
        }
    }
    return a;
}

float truePeakOf (const Audio& a, double fs)
{
    LoudnessMeter m;
    m.prepare (fs, static_cast<int> (a.size()));
    feedAll (m, a);
    return m.maxTruePeakDb();
}

void testTruePeakFilter()
{
    for (double fs : kRates)
    {
        LoudnessMeter m;
        m.prepare (fs, 2);
        const int factor = expectedOversampling (fs);
        const int taps = Access::tapsPerPhase();
        CHECK (taps == 12);
        CHECK (Access::interpolatedPhases (m) == factor - 1);    // the remaining phase is the samples themselves

        for (int p = 0; p < factor - 1; ++p)
        {
            const auto h = Access::phaseTaps (m, p);
            const double fraction = (p + 1.0) / factor;         // where between two samples this phase looks

            // Unity gain at DC.
            double sum = 0.0;
            for (double v : h) sum += v;
            CHECK_NEAR (sum, 1.0, 1e-6);

            // Linear phase as a whole: phase p is phase (factor - 2 - p) backwards.
            const auto mirror = Access::phaseTaps (m, factor - 2 - p);
            for (int j = 0; j < taps; ++j)
                CHECK_NEAR (h[static_cast<size_t> (j)], mirror[static_cast<size_t> (taps - 1 - j)], 1e-6);

            // It is a band-limited interpolator: a sine at f comes out as the same sine moved by
            // `fraction` of a sample. Tap j sits j - (taps/2 - 1) samples from the earlier of the
            // two samples the point lies between.
            const auto gain = [&] (double f)
            {
                std::complex<double> g = 0.0;
                for (int j = 0; j < taps; ++j)
                    g += h[static_cast<size_t> (j)] * std::polar (1.0, 2.0 * kPi * f * (j - (taps / 2 - 1)));
                return g * std::polar (1.0, -2.0 * kPi * f * fraction);      // 1 for an ideal interpolator
            };
            double worst = 0.0;
            for (double f = 0.0; f <= 0.25; f += 0.005)
                worst = std::max (worst, std::abs (gain (f) - 1.0));
            CHECK_MSG (worst < 0.006, "phase %d at %.0f Hz: error %.5f up to fs/4 (0.05 dB is 0.0058)", p, fs, worst);
            CHECK_MSG (db (std::abs (gain (0.4))) > -1.0, "phase %d at %.0f Hz: %.3f dB at 0.4 fs", p, fs, db (std::abs (gain (0.4))));
        }
    }
}

void testTruePeak()
{
    for (double fs : kRates)
    {
        const int factor = expectedOversampling (fs);
        const int n = static_cast<int> (0.5 * fs);

        // fs/4 at 45 degrees: every sample is at 0.7071 (-3.01 dBFS), the peaks of 1.0 lie
        // exactly half way between samples.
        {
            const Audio a = tone (n, fs / 4.0, fs, 1.0, 1, kPi / 4.0);
            CHECK_NEAR (testutil::toDb (testutil::maxAbs (a[0])), -3.01, 0.001);
            const float started = truePeakOf (a, fs);              // as it comes, starting on a sample of 0.7071
            const float steady = truePeakOf (faded (a, fs), fs);
            if (factor > 1)
            {
                CHECK_NEAR (started, 0.0, 0.2);     // the requirement
                CHECK_NEAR (steady, 0.0, 0.2);
                CHECK_NEAR (steady, 0.0, 0.05);     // the interpolator lands on the half-sample point
            }
            else
            {
                CHECK_NEAR (started, -3.01, 0.001); // no oversampling from 176.4 kHz: the sample peak
                CHECK_NEAR (steady, -3.01, 0.001);
            }
        }

        // Full-scale 1 kHz sine.
        CHECK_NEAR (truePeakOf (tone (n, 1000.0, fs, 1.0, 1), fs), 0.0, 0.05);
        CHECK_NEAR (truePeakOf (tone (n, 1000.0, fs, 1.0, 2), fs), 0.0, 0.05);

        // The sine tests of EBU Tech 3341 at 0.5 full scale: -6.02 dBTP each. fs/4 at 0 degrees
        // has its peaks on the samples; fs/6 at 60 and fs/8 at 67.5 degrees have them half way.
        CHECK_NEAR (truePeakOf (faded (tone (n, fs / 4.0, fs, 0.5, 2, 0.0), fs), fs), -6.02, 0.05);
        if (factor > 1)
        {
            CHECK_NEAR (truePeakOf (faded (tone (n, fs / 6.0, fs, 0.5, 2, kPi / 3.0), fs), fs), -6.02, 0.05);
            CHECK_NEAR (truePeakOf (faded (tone (n, fs / 8.0, fs, 0.5, 2, 3.0 * kPi / 8.0), fs), fs), -6.02, 0.05);
        }

        // A steady level reads as that level (also negative).
        const Audio level (1, std::vector<float> (static_cast<size_t> (n), 0.25f));
        const Audio negative (1, std::vector<float> (static_cast<size_t> (n), -0.25f));
        CHECK_NEAR (truePeakOf (faded (level, fs), fs), -12.0412, 0.001);
        CHECK_NEAR (truePeakOf (faded (negative, fs), fs), -12.0412, 0.001);

        // The same level switched on from one sample to the next is an inter-sample over with a
        // known size: the band-limited step sum of sinc (t - n), n >= 0, is 1/2 + 2/pi = 1.1366
        // half a sample after the step (+1.11 dB) and tops out at 1.1411 (+1.15 dB).
        {
            const float over = truePeakOf (level, fs) - (-12.0412f);
            if (factor > 1)
                CHECK_MSG (over > 1.11f - 0.15f && over < 1.15f + 0.02f, "step reads %.3f dB over its level at %.0f Hz", static_cast<double> (over), fs);
            else
                CHECK_NEAR (over, 0.0, 0.001);
        }

        // One sample in silence: band-limited, that is a sinc whose top is the sample.
        {
            Audio a (1, std::vector<float> (static_cast<size_t> (n), 0.0f));
            a[0][static_cast<size_t> (n / 2)] = -0.5f;
            CHECK_NEAR (truePeakOf (a, fs), -6.0206, 0.001);
        }

        // Never below the largest sample, whatever the signal.
        {
            const Audio a { testutil::noise (n, 5, 0.8f), testutil::noise (n, 6, 0.3f) };
            const double samplePeak = testutil::toDb (std::max (testutil::maxAbs (a[0]), testutil::maxAbs (a[1])));
            const float tp = truePeakOf (a, fs);
            CHECK (tp >= samplePeak - 1e-4);
            CHECK (tp < samplePeak + 6.0);      // and not absurdly above it
        }

        // A waveform known between the samples: five partials under 8.4 kHz with a smooth fade
        // in and out. Its true peak is found by evaluating the formula 64 times per sample.
        {
            const double partials[5][3] = { { 523.25, 0.30, 0.3 }, { 1567.98, 0.25, 1.1 }, { 3135.96, 0.20, 2.0 },
                                            { 5919.91, 0.15, 4.4 }, { 8372.02, 0.10, 5.3 } };       // Hz, amplitude, phase
            const int count = static_cast<int> (0.1 * fs);
            const double fade = 0.02 * fs;
            const auto value = [&] (double t)      // t in samples
            {
                const double edge = std::min (t, (count - 1) - t);
                const double envelope = edge >= fade ? 1.0 : 0.5 - 0.5 * std::cos (kPi * edge / fade);
                double v = 0.0;
                for (const auto& p : partials) v += p[1] * std::sin (2.0 * kPi * p[0] * t / fs + p[2]);
                return envelope * v;
            };

            Audio a (2, std::vector<float> (static_cast<size_t> (count + 64), 0.0f));    // peak in the right channel only
            for (int i = 0; i < count; ++i) a[1][static_cast<size_t> (i)] = static_cast<float> (value (i));

            double truePeak = 0.0;
            const int fine = 64;
            for (int i = 0; i <= (count - 1) * fine; ++i) truePeak = std::max (truePeak, std::abs (value (static_cast<double> (i) / fine)));

            // The interpolated points are a quarter (or half, or whole) sample apart at an
            // effective rate of at least 176.4 kHz, which for content up to 8.4 kHz can miss
            // the top by at most 0.1 dB; the filter adds up to 0.03 dB either way.
            const float tp = truePeakOf (a, fs);
            CHECK_MSG (tp <= db (truePeak) + 0.05 && tp >= db (truePeak) - 0.15, "%.0f Hz: read %.4f dBTP, waveform peaks at %.4f", fs, static_cast<double> (tp), db (truePeak));
            CHECK (tp >= testutil::toDb (testutil::maxAbs (a[1])) - 1e-4);
        }
    }

    // The reading is the maximum since reset.
    {
        const double fs = 48000.0;
        Audio a = tone (48000, 1000.0, fs, 0.5, 2);
        for (size_t i = 12000; i < a[0].size(); ++i) { a[0][i] *= 0.01f; a[1][i] *= 0.01f; }
        LoudnessMeter m;
        m.prepare (fs, 2);
        CHECK (m.maxTruePeakDb() == -100.0f);
        feedAll (m, a);
        CHECK_NEAR (m.maxTruePeakDb(), -6.02, 0.05);
        m.reset();
        CHECK (m.maxTruePeakDb() == -100.0f);
        feed (m, a, 24000, 24000);
        CHECK_NEAR (m.maxTruePeakDb(), -46.02, 0.05);
    }
}

// ------------------------------------------------------------------------------------------------
// Properties every module must have
// ------------------------------------------------------------------------------------------------

void testBlockSizeInvariance()
{
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (int channels : { 1, 2 })
        {
            const int step = stepSamples (fs);
            const int n = 36 * step + 123;      // long enough for a short-term value, not a whole number of sub-blocks

            // Noise with a level jump plus a tone, so all four readings keep changing.
            Audio a;
            for (int ch = 0; ch < channels; ++ch)
            {
                auto x = testutil::noise (n, static_cast<uint32_t> (40 + ch), 0.4f);
                const auto t = testutil::sine (n, 3000.0 + 500.0 * ch, fs, 0.3f);
                for (int i = 0; i < n; ++i)
                {
                    const float level = i < 13 * step ? 0.05f : (i < 26 * step ? 1.0f : 0.3f);
                    x[static_cast<size_t> (i)] = level * (x[static_cast<size_t> (i)] + t[static_cast<size_t> (i)]);
                }
                a.push_back (std::move (x));
            }

            // One sample at a time, remembering all four readings after every sample.
            std::vector<std::array<float, 4>> expected (static_cast<size_t> (n));
            LoudnessMeter single;
            single.prepare (fs, channels);
            for (int i = 0; i < n; ++i)
            {
                feed (single, a, i, 1);
                expected[static_cast<size_t> (i)] = readings (single);
            }
            // The comparison must not be between four floors.
            for (float v : expected.back()) CHECK (v > -100.0f && std::isfinite (v));

            for (int maxBlock : { 7, 512, 3 * step + 11 })
            {
                LoudnessMeter m;
                m.prepare (fs, channels);
                int mismatches = 0;
                testutil::forRandomBlocks (n, maxBlock, static_cast<uint32_t> (maxBlock), [&] (int pos, int count)
                {
                    const float* ptr[2] = { a[0].data() + pos, channels > 1 ? a[1].data() + pos : nullptr };
                    m.process (ptr, count);
                    if (readings (m) != expected[static_cast<size_t> (pos + count - 1)]) ++mismatches;
                });
                CHECK_MSG (mismatches == 0, "%d block ends differ at %.0f Hz, %d ch, blocks up to %d", mismatches, fs, channels, maxBlock);
            }

            // Everything in one call.
            LoudnessMeter whole;
            whole.prepare (fs, channels);
            feed (whole, a, 0, n, n);
            CHECK (readings (whole) == expected.back());
        }
    }
}

void testNoAllocation()
{
    for (double fs : { 44100.0, 192000.0 })
    {
        for (int channels : { 1, 2 })
        {
            const int n = static_cast<int> (4.0 * fs);
            const Audio a { testutil::noise (n, 51, 0.5f), testutil::noise (n, 52, 0.5f) };

            LoudnessMeter m;
            m.prepare (fs, channels);
            long allocs = 0;
            for (int maxBlock : { 1, 64, 4096, 30000 })      // 30000 spans several sub-blocks at 44.1 kHz
            {
                testutil::forRandomBlocks (maxBlock == 1 ? 3000 : n, maxBlock, 9, [&] (int pos, int count)
                {
                    const float* ptr[2] = { a[0].data() + pos, a[1].data() + pos };
                    testutil::AllocGuard g;
                    m.process (ptr, count);
                    (void) readings (m);
                    allocs += g.count();
                });
            }
            CHECK_MSG (allocs == 0, "%ld allocations in process() at %.0f Hz, %d ch", allocs, fs, channels);
            CHECK (m.integratedLufs() > -100.0f && m.shortTermLufs() > -100.0f);    // the gating code did run

            testutil::AllocGuard g;
            m.reset();
            CHECK (g.count() == 0);
        }
    }
}

void testSilenceAndDecay()
{
    for (double fs : kRates)
    {
        for (int channels : { 1, 2 })
        {
            const int second = static_cast<int> (fs);
            const Audio silence (static_cast<size_t> (channels), std::vector<float> (static_cast<size_t> (5 * second), 0.0f));

            // Silence in: nothing measured, nothing stored.
            LoudnessMeter m;
            m.prepare (fs, channels);
            feedAll (m, silence);
            CHECK (m.momentaryLufs() == -100.0f);
            CHECK (m.shortTermLufs() == -100.0f);
            CHECK (m.integratedLufs() == -100.0f);
            CHECK (m.maxTruePeakDb() == -100.0f);
            CHECK (Access::largestFilterState (m) == 0.0);
            CHECK (Access::largestStoredEnergy (m) == 0.0);

            // Full-scale noise, then silence: the filters must reach exact zero, not linger in
            // the denormal range, and the windows must empty completely.
            Audio burst;
            for (int ch = 0; ch < channels; ++ch) burst.push_back (testutil::noise (second, static_cast<uint32_t> (60 + ch)));
            feedAll (m, burst);
            CHECK (Access::largestFilterState (m) > 0.0);
            const float integratedBefore = m.integratedLufs(), peakBefore = m.maxTruePeakDb();
            CHECK (integratedBefore > -20.0f && peakBefore > -1.0f);

            feed (m, silence, 0, second);      // one second is enough for 600 dB of decay
            CHECK (Access::largestFilterState (m) == 0.0);
            feed (m, silence, second, 4 * second);
            CHECK (Access::largestStoredEnergy (m) == 0.0);
            CHECK (m.momentaryLufs() == -100.0f);
            CHECK (m.shortTermLufs() == -100.0f);
            // The integrated value only gains the three blocks that straddle the end of the
            // burst. With the three that straddled its start, the gated mean goes from
            // (7 + 1.5) / 10 of the burst's energy to (7 + 3) / 13.
            CHECK_NEAR (m.integratedLufs() - integratedBefore, 10.0 * std::log10 ((10.0 / 13.0) / (8.5 / 10.0)), 0.1);
            CHECK (m.maxTruePeakDb() == peakBefore);

            // Nothing of the burst is left in the windows: a tone now reads exactly as on a new meter.
            const Audio probe = tone (4 * second, 440.0, fs, 0.2, channels);
            LoudnessMeter fresh;
            fresh.prepare (fs, channels);
            feedAll (m, probe);
            feedAll (fresh, probe);
            CHECK (m.momentaryLufs() == fresh.momentaryLufs());
            CHECK (m.shortTermLufs() == fresh.shortTermLufs());
        }
    }

    // A level far below anything audible is still "nothing", not NaN.
    {
        LoudnessMeter m;
        m.prepare (48000.0, 2);
        feedAll (m, tone (48000, 997.0, 48000.0, 1e-20, 2));
        CHECK (m.momentaryLufs() == -100.0f);
        CHECK (m.integratedLufs() == -100.0f);
        CHECK (m.maxTruePeakDb() == -100.0f);
        CHECK (allFinite (m));
    }
}

void testExtremeInput()
{
    // +-1e6 (120 dB over full scale) in both channels: finite readings that still follow the formulas.
    for (double fs : { 44100.0, 192000.0 })
    {
        const int n = static_cast<int> (4.0 * fs);
        const Audio a { testutil::noise (n, 71, 1e6f), testutil::noise (n, 72, 1e6f) };
        LoudnessMeter m;
        m.prepare (fs, 2);
        feedAll (m, a);
        CHECK (allFinite (m));

        const Reference r = referenceAt (weightedSquares (a, fs), fs, n);
        CHECK (r.momentary > 100.0);        // far above the top of the histogram
        CHECK_NEAR (m.momentaryLufs(), r.momentary, 1e-3);
        CHECK_NEAR (m.shortTermLufs(), r.shortTerm, 1e-3);
        CHECK_NEAR (m.integratedLufs(), r.integrated, 1e-3);
        CHECK (m.maxTruePeakDb() >= testutil::toDb (std::max (testutil::maxAbs (a[0]), testutil::maxAbs (a[1]))) - 1e-3);
        CHECK (m.maxTruePeakDb() < 130.0f);

        // A full-scale square at +-1e6: the largest sustained level in range.
        Audio square (2, std::vector<float> (static_cast<size_t> (n)));
        for (int i = 0; i < n; ++i) square[0][static_cast<size_t> (i)] = square[1][static_cast<size_t> (i)] = (i / 50) % 2 == 0 ? 1e6f : -1e6f;
        m.reset();
        feedAll (m, square);
        CHECK (allFinite (m));
        CHECK_NEAR (m.integratedLufs(), referenceAt (weightedSquares (square, fs), fs, n).integrated, 1e-3);
    }

    // NaN and infinity are outside the contract, but must not freeze the meter: the readings
    // stay finite and the loudness recovers once clean audio returns.
    {
        const double fs = 48000.0, amp = 0.25;
        Audio a = tone (static_cast<int> (2.0 * fs), 997.0, fs, amp, 2);
        a[0][50000] = std::numeric_limits<float>::quiet_NaN();
        a[1][50010] = std::numeric_limits<float>::infinity();
        a[1][50020] = -std::numeric_limits<float>::infinity();
        LoudnessMeter m;
        m.prepare (fs, 2);
        feedAll (m, a);
        CHECK (allFinite (m));
        CHECK_NEAR (m.momentaryLufs(), toneLufs (amp, 2, 997.0, fs), 0.01);
        CHECK (m.integratedLufs() > -30.0f && m.integratedLufs() < 0.0f);

        // NaN alone leaves the true peak at the tone's own.
        Audio b = tone (static_cast<int> (2.0 * fs), 997.0, fs, amp, 2);
        b[0][50000] = std::numeric_limits<float>::quiet_NaN();
        CHECK_NEAR (truePeakOf (b, fs), db (amp), 0.05);
    }
}

void testResetAndPrepare()
{
    const double fs = 96000.0;
    const Audio first { testutil::noise (static_cast<int> (4.0 * fs), 81, 0.9f), testutil::noise (static_cast<int> (4.0 * fs), 82, 0.9f) };
    const Audio second = tone (static_cast<int> (4.0 * fs) + 77, 250.0, fs, 0.05, 2);

    LoudnessMeter fresh;
    fresh.prepare (fs, 2);
    feedAll (fresh, second);

    // reset() clears everything, including the integrated value and the peak.
    LoudnessMeter m;
    m.prepare (fs, 2);
    feed (m, first, 0, length (first) - 1234);      // stop in the middle of a sub-block
    CHECK (m.integratedLufs() > -100.0f && m.maxTruePeakDb() > -100.0f);
    m.reset();
    for (float v : readings (m)) CHECK (v == -100.0f);
    CHECK (Access::gatedBlocks (m) == 0);
    feedAll (m, second);
    CHECK (readings (m) == readings (fresh));

    // prepare() at a new rate leaves nothing of the old one behind.
    LoudnessMeter again;
    again.prepare (44100.0, 1);
    feed (again, first, 0, 100000);
    again.prepare (fs, 2);
    for (float v : readings (again)) CHECK (v == -100.0f);
    feedAll (again, second);
    CHECK (readings (again) == readings (fresh));

    // Before prepare() the meter is inert.
    LoudnessMeter idle;
    idle.reset();
    feed (idle, first, 0, 5000);
    for (float v : readings (idle)) CHECK (v == -100.0f);

    // Channel counts outside 1..2 are clamped: 0 measures the first channel, 5 the first two.
    const Audio probe = tone (static_cast<int> (fs), 997.0, fs, 0.1, 2);
    LoudnessMeter zero, five;
    zero.prepare (fs, 0);
    five.prepare (fs, 5);
    feedAll (zero, probe);
    feedAll (five, probe);
    CHECK_NEAR (zero.momentaryLufs(), toneLufs (0.1, 1, 997.0, fs), 0.005);
    CHECK_NEAR (five.momentaryLufs(), toneLufs (0.1, 2, 997.0, fs), 0.005);

    // An empty block changes nothing.
    const auto before = readings (five);
    const float* ptr[2] = { probe[0].data(), probe[1].data() };
    five.process (ptr, 0);
    CHECK (readings (five) == before);
}


// ================================================================================================
// Review tests
// ================================================================================================
// Written to break the meter rather than to confirm it: long runs against the standard written out
// for a stream, gating right at the relative gate, signals the earlier tests leave out (DC,
// Nyquist, levels far above full scale) and the complete internal state under block splits.

/** Mean square of every gating block of the signal, in order (400 ms, one every 100 ms). */
std::vector<double> gatingBlocks (const std::vector<double>& sq, double fs)
{
    const int step = stepSamples (fs);
    const int block = 4 * step;
    std::vector<double> blocks;
    for (int start = 0; start + block <= static_cast<int> (sq.size()); start += step)
    {
        long double sum = 0;
        for (int i = start; i < start + block; ++i) sum += sq[static_cast<size_t> (i)];
        blocks.push_back (static_cast<double> (sum / block));
    }
    return blocks;
}

/** The first pass of the standard's gating over the first `count` blocks. */
std::vector<double> aboveAbsoluteGate (const std::vector<double>& blocks, size_t count)
{
    std::vector<double> kept;
    for (size_t i = 0; i < std::min (count, blocks.size()); ++i)
        if (blocks[i] > 0.0 && kOffset + 10.0 * std::log10 (blocks[i]) > kAbsoluteGate)
            kept.push_back (blocks[i]);
    return kept;
}

/** The second pass, with the relative gate moved by shiftLu. */
double gatedLoudness (const std::vector<double>& blocks, double shiftLu = 0.0)
{
    if (blocks.empty())
        return kFloor;

    long double sum = 0;
    for (double z : blocks) sum += z;
    const double gate = static_cast<double> (sum / blocks.size()) * std::pow (10.0, (kRelativeGate + shiftLu) / 10.0);     // as a mean square

    long double gatedSum = 0;
    size_t gatedCount = 0;
    for (double z : blocks)
        if (z > gate) { gatedSum += z; ++gatedCount; }
    return gatedCount > 0 ? lufsOf (static_cast<double> (gatedSum / gatedCount)) : kFloor;
}

struct GateBounds { double low, exact, high; };

/** What a meter that bins its gating blocks 0.1 LU wide may show. It cannot split the one bin the
    relative gate falls into, so it keeps or drops that bin whole: the standard's gating with the
    gate moved by less than one bin. The gated mean only rises with the gate, so the reading must
    lie between the exact results for a gate 0.1 LU lower and 0.1 LU higher. Where no block is that
    close to the gate the three numbers are the same and the reading must be exact. */
GateBounds gateBounds (const std::vector<double>& blocksAboveGate)
{
    const double bin = 0.1 + 1e-9;
    return { gatedLoudness (blocksAboveGate, -bin), gatedLoudness (blocksAboveGate), gatedLoudness (blocksAboveGate, bin) };
}

bool withinGateBounds (float reading, const GateBounds& b)
{
    return static_cast<double> (reading) >= b.low - 1e-3 && static_cast<double> (reading) <= b.high + 1e-3;
}

/** The allocation proofs are only worth something if the guard does see an allocation. */
void testAllocGuardCounts()
{
    volatile size_t size = 64;
    testutil::AllocGuard g;
    std::vector<double> v (size);
    volatile double sink = v[size / 2];
    (void) sink;
    CHECK (g.count() >= 1);
}

// ------------------------------------------------------------------------------------------------
// The loudness cases of EBU Tech 3341: stereo sines at stated levels, expected readings stated by
// the document, tolerance 0.1 LU.
// ------------------------------------------------------------------------------------------------

void testEbuProgrammes()
{
    const auto dbfs = [] (double level) { return std::pow (10.0, level / 20.0); };

    for (double fs : kRates)
    {
        // Cases 1 and 2: 20 s at -23 dBFS and at -33 dBFS read -23.0 and -33.0 on all three scales.
        for (double level : { -23.0, -33.0 })
        {
            LoudnessMeter m;
            m.prepare (fs, 2);
            feedAll (m, tone (static_cast<int> (20.0 * fs), 1000.0, fs, dbfs (level), 2));
            CHECK_NEAR (m.momentaryLufs(), level, 0.1);
            CHECK_NEAR (m.shortTermLufs(), level, 0.1);
            CHECK_NEAR (m.integratedLufs(), level, 0.1);
        }
    }

    // The gating tests so far ran at 48 kHz; these run at the other two families' base rates.
    for (double fs : { 44100.0, 96000.0 })
    {
        // Case 3: -36, -23, -36 dBFS for 10, 60, 10 s.
        CHECK_NEAR (integratedOf ({ { 10.0, dbfs (-36.0) }, { 60.0, dbfs (-23.0) }, { 10.0, dbfs (-36.0) } }, fs, 2), -23.0, 0.1);

        // Case 4: the same between two 10 s stretches at -72 dBFS, which the absolute gate removes.
        CHECK_NEAR (integratedOf ({ { 10.0, dbfs (-72.0) }, { 10.0, dbfs (-36.0) }, { 60.0, dbfs (-23.0) }, { 10.0, dbfs (-36.0) }, { 10.0, dbfs (-72.0) } }, fs, 2), -23.0, 0.1);

        // Case 5: -26, -20, -26 dBFS for 20, 20.1, 20 s. Nothing is gated; the energy mean is -23.0.
        CHECK_NEAR (10.0 * std::log10 ((40.0 * std::pow (10.0, -2.6) + 20.1 * std::pow (10.0, -2.0)) / 60.1), -23.0, 0.01);
        CHECK_NEAR (integratedOf ({ { 20.0, dbfs (-26.0) }, { 20.1, dbfs (-20.0) }, { 20.0, dbfs (-26.0) } }, fs, 2), -23.0, 0.1);
    }

    // Cases 9 and 12: level patterns that put the same energy into every 3 s (0.4 s) window
    // wherever it starts, so the sliding readings must stand still at -23.0 once a window is full.
    for (double fs : { 44100.0, 48000.0, 192000.0 })
    {
        const int step = stepSamples (fs);

        // Short-term: 1.34 s at -20 dBFS, 1.66 s at -30 dBFS, five times.
        CHECK_NEAR (10.0 * std::log10 ((1.34 * 0.01 + 1.66 * 0.001) / 3.0), -23.0, 0.02);
        {
            std::vector<std::pair<double, double>> segments;
            for (int i = 0; i < 5; ++i) { segments.push_back ({ 1.34, dbfs (-20.0) }); segments.push_back ({ 1.66, dbfs (-30.0) }); }
            const Audio a = steppedTone (segments, 1000.0, fs, 2);
            LoudnessMeter m;
            m.prepare (fs, 2);
            int readingsTaken = 0;
            for (int pos = 0; pos + step <= length (a); pos += step)
            {
                feed (m, a, pos, step, 333);
                if (pos + step >= 30 * step) { CHECK_NEAR (m.shortTermLufs(), -23.0, 0.1); ++readingsTaken; }
                else CHECK (m.shortTermLufs() == -100.0f);
            }
            CHECK (readingsTaken == 121);
        }

        // Momentary: 0.18 s at -20 dBFS, 0.22 s at -30 dBFS, 25 times.
        CHECK_NEAR (10.0 * std::log10 ((0.18 * 0.01 + 0.22 * 0.001) / 0.4), -23.0, 0.05);
        {
            std::vector<std::pair<double, double>> segments;
            for (int i = 0; i < 25; ++i) { segments.push_back ({ 0.18, dbfs (-20.0) }); segments.push_back ({ 0.22, dbfs (-30.0) }); }
            const Audio a = steppedTone (segments, 1000.0, fs, 2);
            LoudnessMeter m;
            m.prepare (fs, 2);
            int readingsTaken = 0;
            for (int pos = 0; pos + step <= length (a); pos += step)
            {
                feed (m, a, pos, step, 333);
                if (pos + step >= 4 * step) { CHECK_NEAR (m.momentaryLufs(), -23.0, 0.1); ++readingsTaken; }
                else CHECK (m.momentaryLufs() == -100.0f);
            }
            CHECK (readingsTaken == 97);
        }
    }

    // Case 19 of the true-peak set: fs/4 at 45 degrees, 1.41 times full scale, reads +3.0 dBTP
    // (+0.2 / -0.4). Readings above 0 dBTP are not clipped.
    for (double fs : { 44100.0, 48000.0, 88200.0, 96000.0 })
    {
        const float tp = truePeakOf (faded (tone (static_cast<int> (0.5 * fs), fs / 4.0, fs, 1.41, 2, kPi / 4.0), fs), fs);
        CHECK_MSG (tp <= 3.2f && tp >= 2.6f, "%.3f dBTP at %.0f Hz", static_cast<double> (tp), fs);
    }
}

// ------------------------------------------------------------------------------------------------
// Gating right at the relative gate
// ------------------------------------------------------------------------------------------------

void testGateAtTheHistogramEdge()
{
    // 1 kHz has whole cycles in 100 ms, so every block of a steady stretch has the same energy.
    const double fs = 48000.0, f = 1000.0, loud = 0.1;
    const double loudLufs = toneLufs (loud, 1, f, fs);

    // A short loud stretch and a long quiet one: a fraction p of the blocks is quiet, with an
    // energy q relative to the loud ones. The relative gate then sits at (p q + 1 - p) / 10, and
    // the quiet level that lies r times above the gate is q = r (1 - p) / (10 - r p).
    const double loudSec = 5.0, quietSec = 45.0;
    const double p = quietSec / (loudSec + quietSec);
    const auto quietEnergy = [p] (double luAboveGate)
    {
        const double r = std::pow (10.0, luAboveGate / 10.0);
        return r * (1.0 - p) / (10.0 - r * p);
    };

    // The quiet stretch a little above or below the gate. Whether nine tenths of the programme
    // count or not moves the result by 9.6 LU, so an error of one bin anywhere in the meter's
    // bookkeeping cannot hide. The blocks that straddle the level change shift the gate by about
    // 0.1 LU, which is why the nearest case is 0.25 LU away; the reference knows the real gate.
    for (double luAboveGate : { -0.6, -0.25, 0.25, 0.6 })
    {
        const double q = quietEnergy (luAboveGate);
        const Audio a = steppedTone ({ { loudSec, loud }, { quietSec, loud * std::sqrt (q) } }, f, fs, 1);
        const auto blocks = aboveAbsoluteGate (gatingBlocks (weightedSquares (a, fs), fs), static_cast<size_t> (-1));
        const GateBounds b = gateBounds (blocks);

        LoudnessMeter m;
        m.prepare (fs, 1);
        feedAll (m, a);

        // By the standard: all of it (the energy mean), or the loud stretch alone.
        if (luAboveGate > 0.0) CHECK_NEAR (b.exact, loudLufs + 10.0 * std::log10 (p * q + 1.0 - p), 0.1);
        // Test fix: "the loud stretch alone" is its 47 whole blocks plus the 3 that straddle the change (3/4, 1/2, 1/4 loud, all far above the gate), 0.13 LU under the tone, not the tone itself.
        else                   CHECK_NEAR (b.exact, loudLufs + 10.0 * std::log10 ((47.0 + 1.5 + 1.5 * q) / 50.0), 0.01);

        CHECK_MSG (b.high - b.low < 1e-6, "test signal has blocks within 0.1 LU of the gate (%.4f .. %.4f)", b.low, b.high);
        CHECK_NEAR (m.integratedLufs(), b.exact, 1e-3);
        CHECK (Access::gatedBlocks (m) == blocks.size());
    }

    // The worst case for a histogram: after the loud stretch the level glides slowly through
    // the gate, so the gate's bin holds dozens of blocks on either side of it. The reading is
    // checked after every 100 ms against the bounds a 0.1 LU histogram allows.
    {
        const int loudSamples = static_cast<int> (loudSec * fs), glideSamples = static_cast<int> (60.0 * fs);
        const double startDb = 10.0 * std::log10 (quietEnergy (0.0)) + 0.8, endDb = startDb - 1.6;
        Audio a (1, std::vector<float> (static_cast<size_t> (loudSamples + glideSamples)));
        for (int i = 0; i < length (a); ++i)
        {
            const double levelDb = i < loudSamples ? 0.0 : startDb + (endDb - startDb) * (i - loudSamples) / glideSamples;
            a[0][static_cast<size_t> (i)] = static_cast<float> (loud * std::pow (10.0, levelDb / 20.0) * std::sin (2.0 * kPi * f * i / fs));
        }
        const auto all = gatingBlocks (weightedSquares (a, fs), fs);

        LoudnessMeter m;
        m.prepare (fs, 1);
        const int step = stepSamples (fs);
        int outside = 0, stepsWithBlocksAtTheGate = 0;
        double widest = 0.0;
        for (int k = 1; k * step <= length (a); ++k)
        {
            feed (m, a, (k - 1) * step, step, 1777);
            if (k < 4) continue;

            const auto blocks = aboveAbsoluteGate (all, static_cast<size_t> (k - 3));
            const GateBounds b = gateBounds (blocks);
            if (! withinGateBounds (m.integratedLufs(), b)) ++outside;
            if (b.high - b.low > 0.05) ++stepsWithBlocksAtTheGate;
            widest = std::max (widest, b.high - b.low);
            if (Access::gatedBlocks (m) != blocks.size()) ++outside;
        }
        CHECK_MSG (outside == 0, "%d readings outside what a 0.1 LU histogram allows", outside);
        // The signal did what it was built for: the gate sat among the blocks for many steps.
        CHECK_MSG (stepsWithBlocksAtTheGate > 100, "only %d steps had blocks at the gate (widest bounds %.3f LU)", stepsWithBlocksAtTheGate, widest);
    }
}

/** The contract covers inputs up to +-1e6, 120 dB over full scale. Gating must not stop working
    up there: quiet, loud and quiet again, 20 LU apart, integrates to the loud level (the gate sits
    14.7 LU under it), whatever the absolute level. */
void testGatingAtAnyLevel()
{
    const double fs = 48000.0;
    for (double loud : { 0.05, 50.0, 5e5 })
    {
        const double measured = integratedOf ({ { 20.0, 0.1 * loud }, { 20.0, loud }, { 20.0, 0.1 * loud } }, fs, 2);
        // 197 whole loud blocks and the six that straddle the level changes (3/4, 1/2, 1/4 each).
        const double expected = toneLufs (loud, 2, 997.0, fs) + 10.0 * std::log10 (200.0 / 203.0);
        CHECK_MSG (std::abs (measured - expected) < 0.05, "loud part at %.1f LUFS: integrated %.3f, expected %.3f", toneLufs (loud, 2, 997.0, fs), measured, expected);
    }
}

// ------------------------------------------------------------------------------------------------
// DC and Nyquist
// ------------------------------------------------------------------------------------------------

void testDcAndNyquist()
{
    // What the published 48 kHz filters do to the highest frequency (z = -1): the full shelf gain
    // and the high-pass's pass-band gain. The same holds at every rate, since the pre-warped
    // transform maps the analogue filters' infinite frequency onto Nyquist.
    const double shelfAtNyquist = (kTableShelf.b0 - kTableShelf.b1 + kTableShelf.b2) / (1.0 - kTableShelf.a1 + kTableShelf.a2);
    const double highPassAtNyquist = (kTableHighPass.b0 - kTableHighPass.b1 + kTableHighPass.b2) / (1.0 - kTableHighPass.a1 + kTableHighPass.a2);
    CHECK_NEAR (db (shelfAtNyquist), 3.9998, 1e-3);
    CHECK_NEAR (db (highPassAtNyquist), 0.0433, 1e-3);

    for (double fs : kRates)
    {
        const int factor = expectedOversampling (fs);
        const int second = static_cast<int> (fs);

        for (int channels : { 1, 2 })
        {
            // A constant: no loudness once the high-pass has settled, and the level as true peak.
            {
                const Audio a (static_cast<size_t> (channels), std::vector<float> (static_cast<size_t> (6 * second), 0.5f));
                LoudnessMeter m;
                m.prepare (fs, channels);
                feedAll (m, a);
                CHECK (allFinite (m));
                CHECK (m.momentaryLufs() == -100.0f);
                CHECK (m.shortTermLufs() == -100.0f);
                // Switching it on is a thump, which the first blocks do measure.
                const auto blocks = aboveAbsoluteGate (gatingBlocks (weightedSquares (a, fs), fs), static_cast<size_t> (-1));
                CHECK (! blocks.empty());
                CHECK (Access::gatedBlocks (m) == blocks.size());
                CHECK (withinGateBounds (m.integratedLufs(), gateBounds (blocks)));
                // -6.02 dBTP, plus the inter-sample overshoot of the switch-on step where the meter oversamples.
                if (factor > 1) CHECK (m.maxTruePeakDb() > -6.03f && m.maxTruePeakDb() < -6.02f + 1.17f);
                else            CHECK_NEAR (m.maxTruePeakDb(), -6.0206, 1e-3);
            }

            // A tone riding on a constant reads as the tone alone.
            {
                const Audio clean = tone (4 * second, 997.0, fs, 0.2, channels);
                Audio offset = clean;
                for (auto& x : offset) for (auto& v : x) v += 0.25f;
                LoudnessMeter a, b;
                a.prepare (fs, channels);
                b.prepare (fs, channels);
                feedAll (a, clean);
                feedAll (b, offset);
                CHECK_NEAR (b.momentaryLufs(), a.momentaryLufs(), 1e-3);
                CHECK_NEAR (b.shortTermLufs(), a.shortTermLufs(), 1e-3);
                CHECK_NEAR (b.momentaryLufs(), toneLufs (0.2, channels, 997.0, fs), 0.005);
            }

            // Alternating +1, -1: a full-scale tone at Nyquist. Also 120 dB hotter.
            for (double amp : { 1.0, 1e6 })
            {
                Audio a (static_cast<size_t> (channels), std::vector<float> (static_cast<size_t> (4 * second)));
                for (auto& x : a)
                    for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float> (i % 2 == 0 ? amp : -amp);

                LoudnessMeter m;
                m.prepare (fs, channels);
                feedAll (m, a);
                CHECK (allFinite (m));
                const double expected = kOffset + 10.0 * std::log10 (channels * amp * amp) + db (shelfAtNyquist * highPassAtNyquist);
                CHECK_NEAR (m.momentaryLufs(), expected, 0.01);
                CHECK_NEAR (m.shortTermLufs(), expected, 0.01);
                CHECK_NEAR (m.integratedLufs(), expected, 0.01);

                // At least the samples, and no more than the interpolation filter can make of
                // samples of that size: the largest sum of tap magnitudes of any phase.
                double largestTapSum = 1.0;
                for (int ph = 0; ph < factor - 1; ++ph)
                {
                    double sum = 0.0;
                    for (double v : Access::phaseTaps (m, ph)) sum += std::abs (v);
                    largestTapSum = std::max (largestTapSum, sum);
                }
                CHECK (m.maxTruePeakDb() >= static_cast<float> (db (amp)) - 1e-4f);
                CHECK (m.maxTruePeakDb() <= static_cast<float> (db (amp * largestTapSum)) + 1e-4f);
            }
        }
    }
}

// ------------------------------------------------------------------------------------------------
// True peak against the definition
// ------------------------------------------------------------------------------------------------

/** Every interpolated point summed directly from the whole signal (zero outside it), with the
    meter's own filter. The filter's quality is tested elsewhere; this is about the streaming:
    the right samples under the right taps, at every position of the meter's history buffer. */
double literalTruePeakDb (const LoudnessMeter& m, const Audio& a)
{
    const int taps = Access::tapsPerPhase(), phases = Access::interpolatedPhases (m);
    std::vector<std::vector<double>> h;
    for (int p = 0; p < phases; ++p) h.push_back (Access::phaseTaps (m, p));

    double peak = 0.0;
    for (const auto& x : a)
    {
        const int n = static_cast<int> (x.size());
        for (int i = 0; i < n; ++i)
            peak = std::max (peak, static_cast<double> (std::abs (x[static_cast<size_t> (i)])));

        // The point a fraction of a sample after sample `at`: tap j lies on sample at + j - (taps/2 - 1).
        for (int at = -taps; at < n + taps; ++at)
        {
            for (const auto& phase : h)
            {
                double acc = 0.0;
                for (int j = 0; j < taps; ++j)
                {
                    const int k = at + j - (taps / 2 - 1);
                    if (k >= 0 && k < n) acc += phase[static_cast<size_t> (j)] * static_cast<double> (x[static_cast<size_t> (k)]);
                }
                peak = std::max (peak, std::abs (acc));
            }
        }
    }
    return db (peak);
}

void testTruePeakAgainstDefinition()
{
    for (double fs : kRates)
    {
        for (int channels : { 1, 2 })
        {
            // Noise bursts and single samples in silence, different in each channel, ending in
            // silence so that the last interpolated points are complete when the stream stops.
            const int n = static_cast<int> (0.6 * fs) + 37;
            Audio a;
            for (int ch = 0; ch < channels; ++ch)
            {
                auto x = testutil::noise (n, static_cast<uint32_t> (90 + ch), ch == 0 ? 0.6f : 0.9f);
                for (int i = 0; i < n; ++i)
                {
                    const int section = i / (n / 10);
                    if ((section + ch) % 3 == 1 || i >= n - 40) x[static_cast<size_t> (i)] = 0.0f;
                }
                x[static_cast<size_t> (n / 10 + n / 20 + 7 * ch)] = ch == 0 ? 0.3f : -0.2f;
                a.push_back (std::move (x));
            }

            LoudnessMeter m;
            m.prepare (fs, channels);
            const double expected = literalTruePeakDb (m, a);

            for (int maxBlock : { 1, 5, 13, 4096 })
            {
                m.reset();
                testutil::forRandomBlocks (n, maxBlock, static_cast<uint32_t> (maxBlock + channels), [&] (int pos, int count) { feed (m, a, pos, count, count); });
                CHECK_MSG (std::abs (m.maxTruePeakDb() - expected) < 1e-4, "%.0f Hz, %d ch, blocks up to %d: %.6f dBTP, by the definition %.6f",
                           fs, channels, maxBlock, static_cast<double> (m.maxTruePeakDb()), expected);
            }

            // The right channel alone must give the same reading through a mono meter:
            // nothing of the left channel's history leaks into it.
            if (channels == 2)
            {
                const Audio right { a[1] };
                LoudnessMeter mono;
                mono.prepare (fs, 1);
                feedAll (mono, right);
                CHECK_NEAR (mono.maxTruePeakDb(), literalTruePeakDb (mono, right), 1e-4);
            }
        }
    }
}

// ------------------------------------------------------------------------------------------------
// The whole state under block splits
// ------------------------------------------------------------------------------------------------

/** The readings only change every 100 ms, so equal readings could hide a difference in what the
    meter carries between calls. Here every member is compared, bit for bit, at many positions,
    between a meter fed one sample at a time and meters fed in random blocks. */
void testStateIsSplitInvariant()
{
    for (double fs : kRates)
    {
        for (int channels : { 1, 2 })
        {
            const int step = stepSamples (fs);
            const int n = 34 * step + 4321;

            // Noise, 1.2 s of digital silence (the filter states are flushed inside it), then
            // quieter noise with a tone.
            Audio a;
            for (int ch = 0; ch < channels; ++ch)
            {
                auto x = testutil::noise (n, static_cast<uint32_t> (120 + ch), 0.5f);
                const auto t = testutil::sine (n, 180.0 + 2000.0 * ch, fs, 0.2f);
                for (int i = 0; i < n; ++i)
                {
                    auto& v = x[static_cast<size_t> (i)];
                    if (i >= 8 * step + 11 && i < 20 * step + 11) v = 0.0f;
                    else if (i >= 20 * step + 11) v = 0.05f * v + t[static_cast<size_t> (i)];
                }
                a.push_back (std::move (x));
            }

            LoudnessMeter single, small, large;
            single.prepare (fs, channels);
            small.prepare (fs, channels);
            large.prepare (fs, channels);

            std::mt19937 rng (static_cast<uint32_t> (fs) + static_cast<uint32_t> (channels));
            int mismatches = 0, comparisons = 0, silentComparisons = 0;
            bool flushedThroughout = true;
            for (int pos = 0; pos < n;)
            {
                const int count = std::min (n - pos, 1 + static_cast<int> (rng() % static_cast<uint32_t> (2 * step)));
                feed (single, a, pos, count, 1);
                testutil::forRandomBlocks (count, 9, static_cast<uint32_t> (rng()), [&] (int offset, int c) { feed (small, a, pos + offset, c, c); });
                testutil::forRandomBlocks (count, 3 * step, static_cast<uint32_t> (rng()), [&] (int offset, int c) { feed (large, a, pos + offset, c, c); });
                pos += count;

                const auto expected = Access::state (single);
                if (Access::state (small) != expected) ++mismatches;
                if (Access::state (large) != expected) ++mismatches;
                ++comparisons;
                // Test fix: the window was one step wide but feeds run up to two, so at 44.1 and 96 kHz no comparison landed in it; the K-weighting's ~38 Hz poles fall below the 1e-30 flush in ~0.29 s, so from 0.4 s into the silence to its end the states must be zero.
                if (pos > 12 * step && pos <= 20 * step + 11)
                {
                    ++silentComparisons;
                    flushedThroughout = flushedThroughout && Access::largestFilterState (single) == 0.0;
                }
            }
            CHECK_MSG (mismatches == 0, "%d of %d state comparisons differ at %.0f Hz, %d ch", mismatches, 2 * comparisons, fs, channels);
            CHECK (comparisons > 20);
            CHECK_MSG (silentComparisons > 0 && flushedThroughout, "%.0f Hz, %d ch: %d comparisons in the silence, flushed %d",
                       fs, channels, silentComparisons, static_cast<int> (flushedThroughout));
            CHECK (single.integratedLufs() > -100.0f && single.shortTermLufs() > -100.0f && single.maxTruePeakDb() > -100.0f);
        }
    }
}

// ------------------------------------------------------------------------------------------------
// Ten minutes
// ------------------------------------------------------------------------------------------------

/** BS.1770-4 for a stream, as literally as a stream allows: every window is summed afresh, sample
    by sample, from the weighted squares of its own samples, and every gating block is kept. */
class StreamReference
{
public:
    StreamReference (double fs, int channels)
        : step_ (stepSamples (fs)), shelf_ (referenceShelf (fs)), highPass_ (referenceHighPass (fs)),
          filters_ (static_cast<size_t> (channels)), ring_ (static_cast<size_t> (30 * step_), 0.0) {}

    /** One sample per channel. Returns true when this sample completed a 100 ms step. */
    bool push (const float* frame)
    {
        long double sum = 0;
        for (size_t ch = 0; ch < filters_.size(); ++ch)
        {
            Filter& f = filters_[ch];
            const long double in = frame[ch];
            const long double v = shelf_.b0 * in + shelf_.b1 * f.x1 + shelf_.b2 * f.x2 - shelf_.a1 * f.v1 - shelf_.a2 * f.v2;
            const long double y = highPass_.b0 * v + highPass_.b1 * f.v1 + highPass_.b2 * f.v2 - highPass_.a1 * f.y1 - highPass_.a2 * f.y2;
            f.x2 = f.x1; f.x1 = in;
            f.v2 = f.v1; f.v1 = v;
            f.y2 = f.y1; f.y1 = y;
            sum += y * y;
            samplePeak = std::max (samplePeak, static_cast<double> (std::abs (frame[ch])));
        }
        ring_[pos_] = static_cast<double> (sum);
        pos_ = pos_ + 1 == ring_.size() ? 0 : pos_ + 1;

        if (++fill_ < step_)
            return false;

        fill_ = 0;
        ++steps;
        if (steps >= 4)
        {
            const double z = meanOfNewest (4 * step_);
            momentary = lufsOf (z);
            if (z > 0.0 && kOffset + 10.0 * std::log10 (z) > kAbsoluteGate)
                blocks.push_back (z);
        }
        // The 3 s sum is the expensive one; every third step is plenty.
        shortTermIsCurrent = steps >= 30 && steps % 3 == 0;
        if (shortTermIsCurrent)
            shortTerm = lufsOf (meanOfNewest (30 * step_));
        return true;
    }

    long steps = 0;
    double momentary = kFloor, shortTerm = kFloor, samplePeak = 0.0;
    bool shortTermIsCurrent = false;
    std::vector<double> blocks;         // every gating block above the absolute gate

private:
    struct Filter { long double x1 = 0, x2 = 0, v1 = 0, v2 = 0, y1 = 0, y2 = 0; };

    double meanOfNewest (int count) const
    {
        long double sum = 0;
        size_t i = (pos_ + ring_.size() - static_cast<size_t> (count)) % ring_.size();
        for (int k = 0; k < count; ++k)
        {
            sum += ring_[i];
            i = i + 1 == ring_.size() ? 0 : i + 1;
        }
        return static_cast<double> (sum / count);
    }

    int step_, fill_ = 0;
    Coefs shelf_, highPass_;
    std::vector<Filter> filters_;
    std::vector<double> ring_;          // weighted squares of the last 3 s, summed over channels
    size_t pos_ = 0;
};

/** Programme-like stereo material made on the fly, so that ten minutes need no ten-minute buffer:
    stretches of noise, tones, level glides, silence, material around the absolute gate, some with
    a DC offset, and an occasional full-scale click. */
class Programme
{
public:
    Programme (double fs, uint32_t seed) : fs_ (fs), rng_ (seed), noise_ (seed * 2654435761u + 1u) {}

    void next (float* frame)
    {
        if (left_ == 0)
            newStretch();
        --left_;

        const double progress = 1.0 - static_cast<double> (left_) / static_cast<double> (length_);
        const double gain = std::pow (10.0, (startDb_ + (endDb_ - startDb_) * progress) / 20.0);
        phase_ += 2.0 * kPi * hz_ / fs_;
        if (phase_ > 2.0 * kPi) phase_ -= 2.0 * kPi;

        double l = 0.0, r = 0.0;
        switch (kind_)
        {
            case 0: l = gain * white(); r = gain * white(); break;                              // independent noise
            case 1: l = gain * std::sin (phase_); r = 0.6 * gain * std::sin (phase_ + 1.0); break; // tone
            case 2: l = gain * white(); r = l; break;                                              // the same noise both sides
            default: break;                                                                         // silence
        }
        if (kind_ != 3)
        {
            l += dc_;
            r -= dc_;
        }
        if (left_ == click_)
            l = 1.0;

        frame[0] = static_cast<float> (l);
        frame[1] = static_cast<float> (r);
    }

private:
    double white()
    {
        noise_ ^= noise_ << 13;
        noise_ ^= noise_ >> 17;
        noise_ ^= noise_ << 5;
        return static_cast<double> (noise_) / 2147483648.0 - 1.0;
    }

    void newStretch()
    {
        std::uniform_real_distribution<double> seconds (0.15, 7.0), level (-50.0, -8.0), nearGate (-74.0, -64.0), hz (40.0, 12000.0);
        length_ = left_ = std::max<long> (1, static_cast<long> (seconds (rng_) * fs_));
        kind_ = static_cast<int> (rng_() % 4u);
        hz_ = hz (rng_);

        const uint32_t pick = static_cast<uint32_t> (rng_() % 10u);
        startDb_ = pick < 2 ? nearGate (rng_) : level (rng_);
        endDb_ = pick >= 7 ? level (rng_) : startDb_;       // three in ten glide to another level
        dc_ = rng_() % 5u == 0 ? 0.05 : 0.0;
        click_ = rng_() % 8u == 0 ? length_ / 2 : -1;
        if (kind_ == 3 && length_ > static_cast<long> (4.0 * fs_))
            length_ = left_ = static_cast<long> (4.0 * fs_);
    }

    double fs_;
    std::mt19937 rng_;
    uint32_t noise_;
    long length_ = 1, left_ = 0, click_ = -1;
    int kind_ = 3;
    double hz_ = 1000.0, phase_ = 0.0, startDb_ = -20.0, endDb_ = -20.0, dc_ = 0.0;
};

/** Ten minutes of programme in random blocks, every reading checked against the literal reference
    as it goes: nothing may drift, the histogram must gate like the full list of blocks, and
    nothing may allocate. */
void testTenMinutes()
{
    const double fs = 48000.0;
    const int step = stepSamples (fs);
    const long total = static_cast<long> (612.0 * fs) + 1234;

    LoudnessMeter m;
    m.prepare (fs, 2);
    StreamReference ref (fs, 2);
    Programme programme (fs, 2024);
    std::mt19937 rng (5);

    const int maxBlock = 4096;      // below one step, so no reading is skipped between comparisons
    std::vector<float> left (maxBlock), right (maxBlock);
    long allocs = 0, done = 0;
    int momentaryOff = 0, shortTermOff = 0, integratedOff = 0, countOff = 0, comparisons = 0, gatedComparisons = 0;
    int stepsWithBlocksAtTheGate = 0, stepsWhereTheGateRemovesBlocks = 0;
    double worstMomentary = 0.0, worstShortTerm = 0.0, worstIntegrated = 0.0;
    float lastPeak = -100.0f;
    bool peakFell = false;

    while (done < total)
    {
        int n = 1 + static_cast<int> (rng() % static_cast<uint32_t> (maxBlock));
        if (rng() % 7u == 0) n = 1;
        n = static_cast<int> (std::min<long> (n, total - done));

        bool stepped = false;
        for (int i = 0; i < n; ++i)
        {
            float frame[2];
            programme.next (frame);
            left[static_cast<size_t> (i)] = frame[0];
            right[static_cast<size_t> (i)] = frame[1];
            stepped = ref.push (frame) || stepped;
        }

        const float* ptr[2] = { left.data(), right.data() };
        {
            testutil::AllocGuard g;
            m.process (ptr, n);
            allocs += g.count();
        }
        done += n;

        if (m.maxTruePeakDb() < lastPeak) peakFell = true;
        lastPeak = m.maxTruePeakDb();

        if (! stepped)
            continue;

        ++comparisons;
        const double dm = std::abs (m.momentaryLufs() - ref.momentary);
        worstMomentary = std::max (worstMomentary, dm);
        if (! (dm <= 1e-4)) ++momentaryOff;

        if (ref.shortTermIsCurrent)
        {
            const double ds = std::abs (m.shortTermLufs() - ref.shortTerm);
            worstShortTerm = std::max (worstShortTerm, ds);
            if (! (ds <= 1e-4)) ++shortTermOff;
        }

        if (ref.steps % 5 == 0 || done == total)
        {
            ++gatedComparisons;
            const GateBounds b = gateBounds (ref.blocks);
            if (! withinGateBounds (m.integratedLufs(), b)) ++integratedOff;
            if (Access::gatedBlocks (m) != ref.blocks.size()) ++countOff;
            worstIntegrated = std::max (worstIntegrated, std::abs (m.integratedLufs() - b.exact));
            if (b.high - b.low > 1e-6) ++stepsWithBlocksAtTheGate;
            if (b.exact - gatedLoudness (ref.blocks, -100.0) > 0.5) ++stepsWhereTheGateRemovesBlocks;
        }
    }

    CHECK (ref.steps == total / step);
    CHECK (comparisons == static_cast<int> (ref.steps));
    CHECK_MSG (allocs == 0, "%ld allocations in ten minutes of process()", allocs);
    CHECK_MSG (momentaryOff == 0, "%d momentary readings off, worst by %.6f LU", momentaryOff, worstMomentary);
    CHECK_MSG (shortTermOff == 0, "%d short-term readings off, worst by %.6f LU", shortTermOff, worstShortTerm);
    CHECK_MSG (integratedOff == 0, "%d of %d integrated readings outside what a 0.1 LU histogram allows", integratedOff, gatedComparisons);
    CHECK_MSG (countOff == 0, "%d gating block counts differ", countOff);

    // The run was a real test of the gating: thousands of blocks, the relative gate removing a
    // good part of them, and blocks close to the gate at times.
    CHECK (ref.blocks.size() > 3000);
    CHECK (stepsWhereTheGateRemovesBlocks > gatedComparisons / 2);
    CHECK (stepsWithBlocksAtTheGate > 0);
    // Away from those moments the histogram is exact; over the whole run it stays within a few
    // hundredths of the full list.
    CHECK_MSG (worstIntegrated < 0.1, "integrated up to %.4f LU from the exact gating", worstIntegrated);
    std::printf ("ten minutes: integrated within %.4f LU of the standard's gating\n", worstIntegrated);
    const GateBounds end = gateBounds (ref.blocks);
    CHECK (withinGateBounds (m.integratedLufs(), end));
    CHECK (end.exact > -40.0 && end.exact < -8.0);

    // True peak: the largest reading so far, never falling; the clicks reach full scale.
    CHECK (! peakFell);
    CHECK_NEAR (ref.samplePeak, 1.05, 0.0501);
    CHECK (m.maxTruePeakDb() >= static_cast<float> (db (ref.samplePeak)) - 1e-4f);
    CHECK (m.maxTruePeakDb() < static_cast<float> (db (ref.samplePeak)) + 3.0f);

    // And then a minute of silence: the integrated reading stands, the windows empty.
    const float beforeSilence = m.integratedLufs();
    std::fill (left.begin(), left.end(), 0.0f);
    std::fill (right.begin(), right.end(), 0.0f);
    for (long fed = 0; fed < static_cast<long> (60.0 * fs); fed += maxBlock)
    {
        float frame[2] = { 0.0f, 0.0f };
        for (int i = 0; i < maxBlock; ++i) ref.push (frame);
        const float* ptr[2] = { left.data(), right.data() };
        m.process (ptr, maxBlock);
    }
    CHECK (withinGateBounds (m.integratedLufs(), gateBounds (ref.blocks)));
    CHECK_NEAR (m.integratedLufs(), beforeSilence, 0.05);
    CHECK (Access::gatedBlocks (m) == ref.blocks.size());
    CHECK (m.momentaryLufs() == -100.0f && m.shortTermLufs() == -100.0f);
    CHECK (Access::largestFilterState (m) == 0.0 && Access::largestStoredEnergy (m) == 0.0);
}

} // namespace

int main()
{
    testCoefficients();
    testKWeightingMagnitude();
    testTone997();
    testWindowTiming();
    testGating();
    testTruePeakFilter();
    testTruePeak();
    testBlockSizeInvariance();
    testNoAllocation();
    testSilenceAndDecay();
    testExtremeInput();
    testResetAndPrepare();

    testAllocGuardCounts();
    testEbuProgrammes();
    testGateAtTheHistogramEdge();
    testGatingAtAnyLevel();
    testDcAndNyquist();
    testTruePeakAgainstDefinition();
    testStateIsSplitInvariant();
    testTenMinutes();
    return testutil::finish ("test_loudness");
}
