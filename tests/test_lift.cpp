// Tests for Lift, the low-level lift (upward compression).
//
// Where an expectation is a number, it comes from a closed form, a hand-worked value or the slow
// reference in this file: the lift written straight from its specification in double precision, with
// a brute-force peak hold. The module's own output is only compared with itself where that is the
// property under test (block-size invariance, reset, channel symmetry).
//
// Most tests read the applied gain from the audio itself: on a constant bed, output / delayed input
// is the gain of that sample.

#include "TestUtil.h"

#include "lufsmaxx/Lift.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>

using namespace lufsmaxx;
using testutil::AllocGuard;

namespace {

constexpr double kPiRef = 3.14159265358979323846;
constexpr int kMaxBlock = 512;
constexpr float kBed = 0.01f;       // -40 dB: far below the default taper, so it gets the full lift

/** Supported sample rates with round (seconds * fs) for the default look-ahead (5 ms) and switch fade
    (20 ms), worked out by hand. At 44.1 kHz the float nearest to 0.005 is a little below it, so the
    product is 220.49999.. and rounds down. */
struct Rate { double fs; int lookahead; int fade; };
constexpr Rate kRates[] = {
    { 44100.0, 220, 882 },   { 48000.0, 240, 960 },    { 88200.0, 441, 1764 },
    { 96000.0, 480, 1920 },  { 176400.0, 882, 3528 },  { 192000.0, 960, 3840 },
};

//======================================================================================================
// Audio buffers and ways of running the module

using Audio = std::vector<std::vector<float>>;      // [channel][sample]

int numSamples (const Audio& a) { return a.empty() ? 0 : static_cast<int> (a.front().size()); }
int numChannels (const Audio& a) { return static_cast<int> (a.size()); }

Audio constant (int n, int numCh, float value)
{
    return Audio (static_cast<size_t> (numCh), std::vector<float> (static_cast<size_t> (n), value));
}

int toSamples (double seconds, double fs) { return static_cast<int> (std::lround (seconds * fs)); }

void processInPlace (Lift& lift, Audio& a, int offset, int n)
{
    float* ptrs[kMaxChannels] = { nullptr, nullptr };
    for (int ch = 0; ch < numChannels (a) && ch < kMaxChannels; ++ch)
        ptrs[ch] = a[ch].data() + offset;
    lift.process (ptrs, n);
}

/** Blocks of a fixed size. */
Audio run (Lift& lift, const Audio& in, int block = kMaxBlock)
{
    Audio out = in;
    for (int pos = 0; pos < numSamples (in); pos += block)
        processInPlace (lift, out, pos, std::min (block, numSamples (in) - pos));
    return out;
}

/** Pseudo-random block sizes. `after (offset, n)` runs after each block; allocations made inside
    process() are added to *allocs. */
Audio runRandom (Lift& lift, const Audio& in, int maxBlock, uint32_t seed,
                 const std::function<void (int, int)>& after = {}, long* allocs = nullptr)
{
    Audio out = in;
    long count = 0;
    testutil::forRandomBlocks (numSamples (in), maxBlock, seed, [&] (int offset, int n)
    {
        {
            AllocGuard guard;
            processInPlace (lift, out, offset, n);
            count += guard.count();
        }
        if (after)
            after (offset, n);
    });
    if (allocs != nullptr)
        *allocs += count;
    return out;
}

Lift makeLift (double fs, int numCh, const LiftTuning& tuning, bool on, float amountDb)
{
    Lift lift;
    lift.prepare (fs, numCh, kMaxBlock, tuning);
    lift.setParams (on, amountDb);
    return lift;
}

/** The input `delay` samples late, zeros first: what a pure delay must produce. */
Audio delayed (const Audio& in, int delay)
{
    Audio out = in;
    for (size_t ch = 0; ch < in.size(); ++ch)
        for (int i = 0; i < numSamples (in); ++i)
            out[ch][i] = i >= delay ? in[ch][i - delay] : 0.0f;
    return out;
}

/** Bit for bit, from sample `from` on. Tells +0 from -0. */
bool sameBits (const Audio& a, const Audio& b, int from = 0)
{
    if (a.size() != b.size() || numSamples (a) != numSamples (b))
        return false;
    const int n = numSamples (a) - from;
    for (size_t ch = 0; ch < a.size(); ++ch)
        if (n > 0 && std::memcmp (a[ch].data() + from, b[ch].data() + from, static_cast<size_t> (n) * sizeof (float)) != 0)
            return false;
    return true;
}

bool allFinite (const Audio& a)
{
    for (const auto& ch : a)
        for (float v : ch)
            if (! std::isfinite (v)) return false;
    return true;
}

/** Largest |a - b| / |b| over all samples. Equal samples (both zero included) count as 0; a non-finite
    sample or a non-zero against a zero gives infinity. */
double maxRelativeError (const Audio& a, const Audio& b)
{
    double worst = 0.0;
    for (size_t ch = 0; ch < a.size(); ++ch)
        for (size_t i = 0; i < a[ch].size(); ++i)
        {
            const double x = a[ch][i], y = b[ch][i];
            if (x == y)
                continue;
            if (! std::isfinite (x) || ! std::isfinite (y) || y == 0.0)
                return std::numeric_limits<double>::infinity();
            worst = std::max (worst, std::abs (x - y) / std::abs (y));
        }
    return worst;
}

double maxAbsDifference (const Audio& a, const Audio& b)
{
    double worst = 0.0;
    for (size_t ch = 0; ch < a.size(); ++ch)
        for (size_t i = 0; i < a[ch].size(); ++i)
            worst = std::max (worst, std::abs (static_cast<double> (a[ch][i]) - static_cast<double> (b[ch][i])));
    return worst;
}

/** Gain in dB that output sample n received, read from the audio (the input sample it came from must not be 0). */
double appliedDb (const Audio& in, const Audio& out, int ch, int n, int lookahead)
{
    return 20.0 * std::log10 (static_cast<double> (out[ch][n]) / static_cast<double> (in[ch][n - lookahead]));
}

/** Level of the last `window` output samples against the input they came from, in dB. */
double levelChangeDb (const Audio& in, const Audio& out, int ch, int lookahead, int window)
{
    double sumIn = 0.0, sumOut = 0.0;
    for (int i = numSamples (in) - window; i < numSamples (in); ++i)
    {
        sumIn += static_cast<double> (in[ch][i - lookahead]) * in[ch][i - lookahead];
        sumOut += static_cast<double> (out[ch][i]) * out[ch][i];
    }
    return 10.0 * std::log10 (sumOut / sumIn);
}

//======================================================================================================
// Test signals

/** Noise in segments of random length and level, as a lift meets it: quiet beds, loud passages,
    short bursts around the ceiling and digital silence. The channels are independent and differ in level. */
Audio programme (int n, int numCh, double fs, uint32_t seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    std::uniform_real_distribution<double> unit (0.0, 1.0);
    Audio a = constant (n, numCh, 0.0f);

    int pos = 0;
    while (pos < n)
    {
        const double kind = unit (rng);
        double seconds = 0.0, levelDb = 0.0;
        bool silent = false;

        if (kind < 0.10)       { seconds = 0.002 + 0.05 * unit (rng); silent = true; }
        else if (kind < 0.30)  { seconds = 0.0005 + 0.005 * unit (rng); levelDb = -3.0 + 9.0 * unit (rng); }   // burst
        else if (kind < 0.50)  { seconds = 0.05 + 0.25 * unit (rng);    levelDb = -8.0 + 10.0 * unit (rng); }  // loud passage
        else                   { seconds = 0.005 + 0.15 * unit (rng);   levelDb = -60.0 + 60.0 * unit (rng); } // anything below the ceiling

        const int length = std::min (n - pos, std::max (1, toSamples (seconds, fs)));
        float amp[kMaxChannels] = { 0.0f, 0.0f };
        amp[0] = static_cast<float> (std::pow (10.0, levelDb / 20.0));
        amp[1] = amp[0] * static_cast<float> (std::pow (10.0, (-6.0 + 12.0 * unit (rng)) / 20.0));

        for (int i = 0; i < length; ++i)
            for (int ch = 0; ch < numCh; ++ch)
                a[ch][pos + i] = silent ? 0.0f : amp[ch] * uni (rng);

        pos += length;
    }
    return a;
}

/** A constant bed with one burst of constant magnitude and alternating sign. */
Audio bedWithBurst (int n, int numCh, float bed, int burstStart, int burstLength, float burstAmp)
{
    Audio a = constant (n, numCh, bed);
    for (auto& ch : a)
        for (int k = 0; k < burstLength; ++k)
            ch[burstStart + k] = (k & 1) != 0 ? -burstAmp : burstAmp;
    return a;
}

//======================================================================================================
// The reference: the specification, the slow and obvious way

double refTaper (double levelDb, const LiftTuning& t)
{
    const double lo = t.fullBelowDb, hi = t.noneAboveDb;
    if (levelDb <= lo) return 1.0;
    if (levelDb >= hi) return 0.0;
    const double u = (levelDb - lo) / (hi - lo);
    return 0.5 + 0.5 * std::cos (kPiRef * std::pow (u, static_cast<double> (t.curve)));
}

/** Cut part of the static curve: 0 up to noneAboveDb, 1 from noneAboveDb + cutRangeDb on, a half cosine between. */
double refCut (double levelDb, const LiftTuning& t)
{
    const double lo = t.noneAboveDb, range = t.cutRangeDb;
    if (levelDb <= lo) return 0.0;
    if (range <= 0.0 || levelDb >= lo + range) return 1.0;
    return 0.5 - 0.5 * std::cos (kPiRef * (levelDb - lo) / range);
}

double refShare (float share) { return share > 0.0f ? std::min (static_cast<double> (share), 1.0) : 0.0; }

double refCoeff (double tau, double fs) { return tau > 0.0 ? 1.0 - std::exp (-1.0 / (tau * fs)) : 1.0; }

struct Reference
{
    Audio out;
    std::vector<double> boostDb;    ///< the boost applied to each output sample
};

/** Lift switched on with a constant amount, starting from the state endless silence leaves behind. */
Reference reference (const Audio& in, double fs, double amountDb, const LiftTuning& t)
{
    const int n = numSamples (in);
    const int la = toSamples (t.lookaheadSec, fs);
    const double attack = refCoeff (t.attackSec, fs);
    const double fast = refCoeff (t.releaseFastSec, fs);
    const double slow = refCoeff (t.releaseSlowSec, fs);
    const double sustainCoeff = refCoeff (t.sustainSec, fs);
    const double quick = refCoeff (t.releaseQuickSec, fs);
    const double easeCoeff = refCoeff (t.cutEaseSec, fs);
    const double q = refShare (t.quickShare), d = refShare (t.cutShare), e = refShare (t.cutEase);

    std::vector<double> peak (static_cast<size_t> (n), 0.0);
    for (const auto& ch : in)
        for (int i = 0; i < n; ++i)
            peak[i] = std::max (peak[i], std::abs (static_cast<double> (ch[i])));

    Reference r;
    r.out = in;
    r.boostDb.assign (static_cast<size_t> (n), 0.0);

    const double silenceTaper = refTaper (-120.0, t);
    double boostMain = amountDb * (silenceTaper - d * refCut (-120.0, t)), boostQuick = boostMain;
    double sustain = 1.0 - silenceTaper;
    double ease = refCut (-120.0, t);

    for (int i = 0; i < n; ++i)
    {
        // Peak over the sample leaving the delay and everything behind it.
        double held = 0.0;
        for (int k = std::max (0, i - la); k <= i; ++k)
            held = std::max (held, peak[k]);

        const double level = held > 0.0 ? std::max (-120.0, 20.0 * std::log10 (held)) : -120.0;
        const double taper = refTaper (level, t), cut = refCut (level, t);
        const double target = amountDb * (taper - d * cut);

        sustain += sustainCoeff * ((1.0 - taper) - sustain);
        ease += easeCoeff * (cut - ease);
        // Two followers of the same target with the same attack, blended.
        boostMain += (target < boostMain ? attack : fast + sustain * (slow - fast)) * (target - boostMain);
        boostQuick += (target < boostQuick ? attack : quick) * (target - boostQuick);
        double boost = q * boostQuick + (1.0 - q) * boostMain;
        // A cut is eased while the level stays loud.
        if (boost < 0.0)
            boost *= 1.0 - e * ease;

        const double gain = std::pow (10.0, boost / 20.0);
        for (size_t ch = 0; ch < in.size(); ++ch)
            r.out[ch][i] = static_cast<float> ((i >= la ? static_cast<double> (in[ch][i - la]) : 0.0) * gain);

        r.boostDb[i] = boost;
    }
    return r;
}

// Float against double arithmetic: the taper, the dB conversions and the gain each differ in the last
// float digit. A wrong sample alignment, time constant or curve is off by orders of magnitude more.
constexpr double kReferenceTolerance = 1e-5;    // relative, about 1e-4 dB
constexpr double kBoostToleranceDb = 1e-4;

//======================================================================================================
// Static curve

void testStaticCurve()
{
    const LiftTuning def;

    // Hand-worked points of the default curve (full lift below -20 dB, none above -1 dB, raised cosine):
    // a quarter, half and three quarters of the way give 0.5 + 0.5 cos (pi/4) = 0.8535534, 0.5 and 0.1464466.
    CHECK_NEAR (Lift::staticGainDb (-15.25f, 10.0f, def), 8.535534, 2e-5);
    CHECK_NEAR (Lift::staticGainDb (-10.5f, 10.0f, def), 5.0, 2e-5);
    CHECK_NEAR (Lift::staticGainDb (-5.75f, 10.0f, def), 1.464466, 2e-5);
    CHECK_NEAR (Lift::staticGainDb (-10.5f, 3.0f, def), 1.5, 1e-5);

    // Both ends are exact: the full amount, and nothing at all.
    for (float level : { -20.0f, -20.5f, -60.0f, -120.0f, -400.0f })
        CHECK_MSG (Lift::staticGainDb (level, 7.0f, def) == 7.0f, "level %g", static_cast<double> (level));
    for (float level : { -1.0f, -0.5f, 0.0f, 6.0f, 120.0f })
        CHECK_MSG (Lift::staticGainDb (level, 7.0f, def) == 0.0f, "level %g", static_cast<double> (level));
    for (float level : { -130.0f, -20.0f, -10.5f, 0.0f })
        CHECK_MSG (Lift::staticGainDb (level, 0.0f, def) == 0.0f, "level %g", static_cast<double> (level));

    // The amount is limited to the parameter range 0..10 dB.
    CHECK (Lift::staticGainDb (-40.0f, 25.0f, def) == 10.0f);
    CHECK (Lift::staticGainDb (-40.0f, -3.0f, def) == 0.0f);
    CHECK_NEAR (Lift::staticGainDb (-10.5f, 25.0f, def), 5.0, 2e-5);

    // The curve exponent bends the taper: u^2 = 1/4 at the half-way level, sqrt (u) = 1/2 at a quarter.
    LiftTuning squared;  squared.curve = 2.0f;
    LiftTuning root;     root.curve = 0.5f;
    CHECK_NEAR (Lift::staticGainDb (-10.5f, 10.0f, squared), 8.535534, 2e-5);
    CHECK_NEAR (Lift::staticGainDb (-15.25f, 10.0f, root), 5.0, 2e-5);

    // Sweeps against the closed form for several curves: bounded, falling with level, and equal to
    // amount * T (L) everywhere.
    LiftTuning wide;     wide.fullBelowDb = -36.0f;  wide.noneAboveDb = -9.0f;  wide.curve = 3.7f;
    LiftTuning narrow;   narrow.fullBelowDb = -6.0f; narrow.noneAboveDb = 0.0f;
    LiftTuning over;     over.fullBelowDb = -2.0f;   over.noneAboveDb = 3.0f;   over.curve = 0.6f;

    for (const LiftTuning& t : { def, squared, root, wide, narrow, over })
        for (float amount : { 0.5f, 4.0f, 10.0f })
        {
            double worst = 0.0;
            bool bounded = true, falling = true;
            float previous = amount;
            for (int step = 0; step <= 1136; ++step)
            {
                const float level = -130.0f + 0.125f * static_cast<float> (step);     // -130 .. +12 dB, exact in float
                const float g = Lift::staticGainDb (level, amount, t);
                worst = std::max (worst, std::abs (static_cast<double> (g) - static_cast<double> (amount) * refTaper (level, t)));
                bounded = bounded && g >= 0.0f && g <= amount;
                falling = falling && g <= previous + 1e-6f;
                previous = g;
            }
            CHECK_MSG (worst <= 2e-5, "closed form: off by %.3g dB (curve %g, amount %g)", worst,
                       static_cast<double> (t.curve), static_cast<double> (amount));
            CHECK (bounded);
            CHECK (falling);
        }

    // The detector reports nothing below -120 dB. A taper placed around that floor shows it:
    // every level from the floor down sits at u = (-120 + 130) / 20 = 1/2.
    LiftTuning deep;  deep.fullBelowDb = -130.0f;  deep.noneAboveDb = -110.0f;
    CHECK_NEAR (Lift::staticGainDb (-120.0f, 10.0f, deep), 5.0, 2e-5);
    CHECK (Lift::staticGainDb (-125.0f, 10.0f, deep) == Lift::staticGainDb (-120.0f, 10.0f, deep));
    CHECK (Lift::staticGainDb (-300.0f, 10.0f, deep) == Lift::staticGainDb (-120.0f, 10.0f, deep));
    CHECK_NEAR (Lift::staticGainDb (-115.0f, 10.0f, deep), 1.464466, 2e-5);
}

//======================================================================================================
// Steady signals settle to the static curve

void testSteadyLevels()
{
    const LiftTuning tuning;

    // Sines, the level measured as output RMS against input RMS. The nominal level is the sine's
    // amplitude; the sampled peak sits within a few hundredths of a dB of it.
    for (const Rate& rate : kRates)
    {
        const bool everyLevel = rate.fs == 48000.0;
        const int n = toSamples (0.4, rate.fs), window = toSamples (0.1, rate.fs);

        for (float amount : { 10.0f, 4.0f })
            for (double levelDb : { -60.0, -30.0, -20.0, -17.0, -14.0, -10.5, -7.0, -4.0, -2.0, -1.0, 0.0, 3.0 })
            {
                if (! everyLevel && levelDb != -30.0 && levelDb != -10.5 && levelDb != -4.0)
                    continue;

                const float amp = static_cast<float> (std::pow (10.0, levelDb / 20.0));
                const Audio in { testutil::sine (n, 1000.0, rate.fs, amp) };
                Lift lift = makeLift (rate.fs, 1, tuning, true, amount);
                const Audio out = runRandom (lift, in, kMaxBlock, 5);

                const double measured = levelChangeDb (in, out, 0, rate.lookahead, window);
                const double expected = static_cast<double> (amount) * refTaper (levelDb, tuning);
                CHECK_MSG (std::abs (measured - expected) <= 0.1, "fs %g, sine at %g dB, amount %g: %.4f dB, closed form %.4f dB",
                           rate.fs, levelDb, static_cast<double> (amount), measured, expected);
                CHECK_MSG (std::abs (measured - static_cast<double> (Lift::staticGainDb (static_cast<float> (levelDb), amount, tuning))) <= 0.1,
                           "fs %g, sine at %g dB, amount %g: %.4f dB is not staticGainDb", rate.fs, levelDb, static_cast<double> (amount), measured);
            }
    }

    // A constant has an exact level, so the match is much closer than the 0.1 dB a sine allows.
    for (double fs : { 44100.0, 96000.0 })
        for (double levelDb : { -80.0, -20.0, -18.0, -12.0, -10.5, -6.0, -3.0, -1.5, -1.0, 0.0, 12.0 })
        {
            const float amp = static_cast<float> (std::pow (10.0, levelDb / 20.0));
            const double exactLevel = 20.0 * std::log10 (static_cast<double> (amp));
            const int la = toSamples (tuning.lookaheadSec, fs);
            const Audio in = constant (toSamples (0.3, fs), 2, -amp);    // negative: the detector must take the magnitude
            Lift lift = makeLift (fs, 2, tuning, true, 8.0f);
            const Audio out = run (lift, in);
            const double expected = 8.0 * refTaper (exactLevel, tuning);
            CHECK_MSG (std::abs (appliedDb (in, out, 0, numSamples (in) - 1, la) - expected) <= 1e-3,
                       "fs %g, constant at %g dB: %.5f dB, expected %.5f dB", fs, levelDb, appliedDb (in, out, 0, numSamples (in) - 1, la), expected);
            CHECK_NEAR (lift.lastBoostDb(), expected, 1e-3);
        }

    // Coming from the other side: after a loud passage a steady sine ends at the same gain.
    {
        const double fs = 48000.0;
        const int loud = toSamples (0.5, fs), n = toSamples (3.0, fs);
        Audio in { testutil::sine (n, 1000.0, fs, static_cast<float> (std::pow (10.0, -10.5 / 20.0))) };
        for (int i = 0; i < loud; ++i)
            in[0][i] = (i & 1) != 0 ? -1.0f : 1.0f;
        Lift lift = makeLift (fs, 1, tuning, true, 10.0f);
        const Audio out = run (lift, in);
        CHECK_NEAR (levelChangeDb (in, out, 0, 240, toSamples (0.1, fs)), 5.0, 0.1);
    }

    // Linked detector: the louder channel sets the gain of both.
    {
        const double fs = 48000.0;
        const int n = toSamples (0.4, fs);
        const float amp = static_cast<float> (std::pow (10.0, -7.0 / 20.0));
        const Audio in { testutil::sine (n, 1000.0, fs, amp * 0.25f), testutil::sine (n, 1000.0, fs, amp) };
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio out = run (lift, in);
        const double expected = 10.0 * refTaper (-7.0, tuning);     // not the 10 * T (-19 dB) the quiet channel would get alone
        CHECK_NEAR (levelChangeDb (in, out, 0, 240, toSamples (0.1, fs)), expected, 0.1);
        CHECK_NEAR (levelChangeDb (in, out, 1, 240, toSamples (0.1, fs)), expected, 0.1);
    }

    // The -120 dB detector floor, seen in the audio: with the taper placed around the floor, a signal
    // at -140 dB is treated as -120 dB (half the amount), not as "below the taper" (all of it).
    {
        LiftTuning deep;  deep.fullBelowDb = -130.0f;  deep.noneAboveDb = -110.0f;
        const Audio in = constant (toSamples (0.3, 48000.0), 1, 1.0e-7f);
        Lift lift = makeLift (48000.0, 1, deep, true, 10.0f);
        const Audio out = run (lift, in);
        CHECK_NEAR (appliedDb (in, out, 0, numSamples (in) - 1, 240), 5.0, 1e-3);
    }
}

//======================================================================================================
// Latency

void testLatency()
{
    const LiftTuning tuning;

    for (const Rate& rate : kRates)
        for (int numCh : { 1, 2 })
        {
            const int la = rate.lookahead;
            Lift lift;
            lift.prepare (rate.fs, numCh, kMaxBlock, tuning);
            CHECK_MSG (lift.latency() == la, "fs %g: latency() = %d, expected %d", rate.fs, lift.latency(), la);

            // The latency belongs to the sample rate, not to the settings.
            bool fixed = true;
            for (bool on : { false, true })
                for (float amount : { 0.0f, 3.0f, 10.0f, 50.0f })
                {
                    lift.setParams (on, amount);
                    fixed = fixed && lift.latency() == la;
                }
            CHECK (fixed);

            const int n0 = 150;
            Audio in = constant (n0 + la + 300, numCh, 0.0f);
            in[0][n0] = 0.75f;
            if (numCh == 2)
                in[1][n0] = -0.5f;

            // Off: the impulse comes out unchanged, exactly la samples late.
            lift.reset();
            lift.setParams (false, 10.0f);
            Audio out = runRandom (lift, in, kMaxBlock, 11);
            CHECK_MSG (sameBits (out, delayed (in, la)), "fs %g, %d ch: off is not a delay of %d", rate.fs, numCh, la);

            // On: still one sample per channel, at the same place.
            lift.reset();
            lift.setParams (true, 10.0f);
            out = runRandom (lift, in, kMaxBlock, 12);
            bool onlyThere = true;
            for (int ch = 0; ch < numCh; ++ch)
                for (int i = 0; i < numSamples (in); ++i)
                    onlyThere = onlyThere && ((out[ch][i] != 0.0f) == (i == n0 + la));
            CHECK_MSG (onlyThere, "fs %g, %d ch: the impulse is not at %d + latency()", rate.fs, numCh, n0);

            // The impulse was seen when it entered the delay: by the time it leaves, the full lift that
            // silence had built up has been pulled back for la + 1 samples at the attack rate. At 0.75
            // (-2.5 dB) the impulse is still inside the taper, so the attack heads for a little more than 0 dB.
            const double target = 10.0 * refTaper (20.0 * std::log10 (0.75), tuning);
            const double expected = target + (10.0 - target) * std::exp (-(la + 1) / (static_cast<double> (tuning.attackSec) * rate.fs));
            for (int ch = 0; ch < numCh; ++ch)
                CHECK_NEAR (appliedDb (in, out, ch, n0 + la, la), expected, 1e-3);

            // A step: nothing before n0 + la, the first sample of the step exactly there.
            Audio step = constant (n0 + la + 300, numCh, 0.0f);
            for (auto& ch : step)
                std::fill (ch.begin() + n0, ch.end(), 0.25f);
            lift.reset();
            out = runRandom (lift, step, kMaxBlock, 13);
            int first = -1;
            for (int i = 0; i < numSamples (step) && first < 0; ++i)
                if (out[0][i] != 0.0f)
                    first = i;
            CHECK_MSG (first == n0 + la, "fs %g: the step arrives at %d, expected %d", rate.fs, first, n0 + la);
        }
}

//======================================================================================================
// Off is a bit-exact delay

/** Programme with values a copy must survive untouched: far above the ceiling, the float limits,
    a denormal and negative zero. */
Audio awkward (int n, int numCh, double fs, uint32_t seed)
{
    Audio a = programme (n, numCh, fs, seed);
    std::mt19937 rng (seed + 99u);
    const float specials[] = { 1.0e6f, -1.0e6f, std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                               std::numeric_limits<float>::min(), 1.0e-42f, -1.0e-42f, -0.0f };
    for (auto& ch : a)
        for (int k = 0; k < 64; ++k)
            ch[rng() % static_cast<uint32_t> (n)] = specials[k % 8];
    return a;
}

void testOffIsExactDelay()
{
    const LiftTuning tuning;
    uint32_t seed = 100;

    for (const Rate& rate : kRates)
        for (int numCh : { 1, 2 })
        {
            const Audio in = awkward (toSamples (0.25, rate.fs), numCh, rate.fs, ++seed);
            const Audio expected = delayed (in, rate.lookahead);

            // Switched off, whatever the amount.
            Lift off = makeLift (rate.fs, numCh, tuning, false, 10.0f);
            CHECK_MSG (sameBits (runRandom (off, in, kMaxBlock, seed), expected), "fs %g, %d ch: off changes the signal", rate.fs, numCh);
            CHECK (off.lastBoostDb() == 0.0f);

            // Switched on with nothing to add.
            Lift zero = makeLift (rate.fs, numCh, tuning, true, 0.0f);
            CHECK_MSG (sameBits (runRandom (zero, in, kMaxBlock, seed), expected), "fs %g, %d ch: amount 0 changes the signal", rate.fs, numCh);
            CHECK (zero.lastBoostDb() == 0.0f);

            // A negative amount is no lift, not a cut.
            Lift negative = makeLift (rate.fs, numCh, tuning, true, -6.0f);
            CHECK (sameBits (run (negative, in), expected));
        }
}

//======================================================================================================
// Against the reference

void testAgainstReference()
{
    const LiftTuning tuning;
    uint32_t seed = 200;

    for (const Rate& rate : kRates)
        for (int numCh : { 1, 2 })
            for (float amount : { 10.0f, 3.3f })
            {
                const Audio in = programme (toSamples (0.2, rate.fs), numCh, rate.fs, ++seed);
                const Reference ref = reference (in, rate.fs, amount, tuning);

                Lift lift = makeLift (rate.fs, numCh, tuning, true, amount);
                int wrongMeter = 0;
                const Audio out = runRandom (lift, in, kMaxBlock, seed, [&] (int offset, int n)
                {
                    // lastBoostDb() is the largest boost of the block that was just processed.
                    const double largest = *std::max_element (ref.boostDb.begin() + offset, ref.boostDb.begin() + offset + n);
                    if (! (std::abs (static_cast<double> (lift.lastBoostDb()) - largest) <= kBoostToleranceDb))
                        ++wrongMeter;
                });

                const double error = maxRelativeError (out, ref.out);
                CHECK_MSG (error <= kReferenceTolerance, "fs %g, %d ch, amount %g: differs from the reference by %.3g",
                           rate.fs, numCh, static_cast<double> (amount), error);
                CHECK_MSG (wrongMeter == 0, "fs %g, %d ch: lastBoostDb() wrong in %d blocks", rate.fs, numCh, wrongMeter);
            }
}

/** Every tuning field that shapes the response is live: changing it changes the output, and the result
    is what the reference gives for the changed tuning. (The two smoothing times of the controls are
    covered by testSwitchFade and testAmountSmoothing.) */
void testTuningFields()
{
    struct Variant { const char* name; void (*change) (LiftTuning&); };
    const Variant variants[] = {
        { "fullBelowDb",         [] (LiftTuning& t) { t.fullBelowDb = -35.0f; } },
        { "noneAboveDb",         [] (LiftTuning& t) { t.noneAboveDb = -6.0f; } },
        { "curve 2",             [] (LiftTuning& t) { t.curve = 2.0f; } },
        { "curve 0.5",           [] (LiftTuning& t) { t.curve = 0.5f; } },
        { "lookaheadSec",        [] (LiftTuning& t) { t.lookaheadSec = 0.001f; } },
        { "lookaheadSec 0",      [] (LiftTuning& t) { t.lookaheadSec = 0.0f; } },
        { "attackSec",           [] (LiftTuning& t) { t.attackSec = 0.0005f; } },
        { "attackSec 0",         [] (LiftTuning& t) { t.attackSec = 0.0f; } },
        { "releaseFastSec",      [] (LiftTuning& t) { t.releaseFastSec = 0.01f; } },
        { "releaseSlowSec",      [] (LiftTuning& t) { t.releaseSlowSec = 0.8f; } },
        { "sustainSec",          [] (LiftTuning& t) { t.sustainSec = 0.02f; } },
        { "sustainSec 0",        [] (LiftTuning& t) { t.sustainSec = 0.0f; } },
        { "instant release",     [] (LiftTuning& t) { t.releaseFastSec = 0.0f; t.releaseSlowSec = 0.0f; } },
        { "slow faster than fast", [] (LiftTuning& t) { t.releaseFastSec = 0.2f; t.releaseSlowSec = 0.02f; } },
        { "quickShare",          [] (LiftTuning& t) { t.quickShare = 0.3f; } },
        { "quickShare 1",        [] (LiftTuning& t) { t.quickShare = 1.0f; } },
        { "releaseQuickSec",     [] (LiftTuning& t) { t.quickShare = 0.5f; t.releaseQuickSec = 0.004f; } },
        { "releaseQuickSec 0",   [] (LiftTuning& t) { t.quickShare = 0.3f; t.releaseQuickSec = 0.0f; } },
        { "cutShare",            [] (LiftTuning& t) { t.cutShare = 0.4f; } },
        { "cutShare 1",          [] (LiftTuning& t) { t.cutShare = 1.0f; } },
        { "cutRangeDb",          [] (LiftTuning& t) { t.cutShare = 0.4f; t.cutRangeDb = 1.5f; } },
        { "cutRangeDb 0",        [] (LiftTuning& t) { t.cutShare = 0.4f; t.cutRangeDb = 0.0f; } },
        { "cutEase",             [] (LiftTuning& t) { t.cutShare = 0.5f; t.cutEase = 0.6f; } },
        { "cutEaseSec",          [] (LiftTuning& t) { t.cutShare = 0.5f; t.cutEase = 0.6f; t.cutEaseSec = 0.004f; } },
        { "cutEaseSec 0",        [] (LiftTuning& t) { t.cutShare = 0.5f; t.cutEase = 0.6f; t.cutEaseSec = 0.0f; } },
        { "cut with quickShare", [] (LiftTuning& t) { t.cutShare = 0.5f; t.cutEase = 0.6f; t.quickShare = 0.4f; } },
    };

    const double fs = 48000.0;
    const Audio in = programme (toSamples (0.6, fs), 2, fs, 300);

    Lift plain = makeLift (fs, 2, LiftTuning {}, true, 10.0f);
    const Audio plainOut = run (plain, in);

    for (const Variant& v : variants)
    {
        LiftTuning t;
        v.change (t);
        Lift lift = makeLift (fs, 2, t, true, 10.0f);
        const Audio out = runRandom (lift, in, kMaxBlock, 301);

        CHECK_MSG (lift.latency() == toSamples (t.lookaheadSec, fs), "%s: latency %d", v.name, lift.latency());
        const double error = maxRelativeError (out, reference (in, fs, 10.0, t).out);
        CHECK_MSG (error <= kReferenceTolerance, "%s: differs from the reference by %.3g", v.name, error);
        CHECK_MSG (maxAbsDifference (out, plainOut) > 1e-3, "%s: the field has no effect", v.name);
    }
}

//======================================================================================================
// Bounds: 0 <= boost <= amount, gain >= 1, one gain for all channels

void testBounds()
{
    const LiftTuning tuning;
    const double fs = 48000.0;
    const int la = 240;

    // Mono, one sample per call, so that lastBoostDb() is the boost of that sample.
    for (float amount : { 6.5f, 10.0f })
    {
        const Audio in = programme (toSamples (1.5, fs), 1, fs, amount > 7.0f ? 400u : 401u);
        const Reference ref = reference (in, fs, amount, tuning);
        Lift lift = makeLift (fs, 1, tuning, true, amount);

        Audio out = in;
        float lowest = 1.0e9f, highest = -1.0e9f;
        double worstBoost = 0.0, worstGain = 0.0;
        for (int i = 0; i < numSamples (in); ++i)
        {
            processInPlace (lift, out, i, 1);
            const float b = lift.lastBoostDb();
            lowest = std::min (lowest, b);
            highest = std::max (highest, b);
            worstBoost = std::max (worstBoost, std::abs (static_cast<double> (b) - ref.boostDb[i]));

            // The reported boost is the gain that the sample really got.
            if (i >= la && in[0][i - la] != 0.0f)
            {
                const double expected = static_cast<double> (in[0][i - la]) * std::pow (10.0, static_cast<double> (b) / 20.0);
                worstGain = std::max (worstGain, std::abs (static_cast<double> (out[0][i]) - expected) / std::abs (expected));
            }
        }
        CHECK_MSG (lowest >= 0.0f, "amount %g: boost down to %g dB", static_cast<double> (amount), static_cast<double> (lowest));
        CHECK_MSG (highest <= amount, "amount %g: boost up to %.9g dB", static_cast<double> (amount), static_cast<double> (highest));
        CHECK_MSG (highest > 0.9f * amount && lowest < 0.1f, "the programme does not exercise the range (%g .. %g dB)",
                   static_cast<double> (lowest), static_cast<double> (highest));
        CHECK_MSG (worstBoost <= kBoostToleranceDb, "boost differs from the reference by %.3g dB", worstBoost);
        CHECK_MSG (worstGain <= 4e-7, "lastBoostDb() and the applied gain disagree by %.3g", worstGain);
    }

    // Stereo with a probe: channel 1 carries a tiny constant, so output / constant is the gain of every
    // sample while channel 0 carries the programme.
    for (const Rate& rate : kRates)
    {
        const float amount = 9.0f, probe = 1.0e-4f;
        Audio in = programme (toSamples (0.5, rate.fs), 2, rate.fs, 410u + static_cast<uint32_t> (rate.lookahead));
        std::fill (in[1].begin(), in[1].end(), probe);
        // A quiet lead-in, so that the full lift is seen at the output whatever the programme starts with.
        std::fill (in[0].begin(), in[0].begin() + toSamples (0.02, rate.fs), 0.0f);

        Lift lift = makeLift (rate.fs, 2, tuning, true, amount);
        const Audio out = runRandom (lift, in, kMaxBlock, 411);

        const double maxGain = std::pow (10.0, static_cast<double> (amount) / 20.0);
        double lowestGain = 1e9, highestGain = 0.0, worstLink = 0.0;
        for (int i = rate.lookahead; i < numSamples (in); ++i)
        {
            const double gain = static_cast<double> (out[1][i]) / static_cast<double> (probe);
            lowestGain = std::min (lowestGain, gain);
            highestGain = std::max (highestGain, gain);

            // Channel 0 got the same gain.
            const double x = in[0][i - rate.lookahead];
            if (x != 0.0)
                worstLink = std::max (worstLink, std::abs (static_cast<double> (out[0][i]) - x * gain) / std::abs (x * gain));
        }
        CHECK_MSG (lowestGain >= 1.0 - 1e-7, "fs %g: gain down to %.9g (the lift must never attenuate)", rate.fs, lowestGain);
        CHECK_MSG (highestGain <= maxGain * (1.0 + 2e-7), "fs %g: gain up to %.9g, limit %.9g", rate.fs, highestGain, maxGain);
        CHECK_MSG (highestGain > 0.9 * maxGain && lowestGain < 1.05, "fs %g: the programme does not exercise the range (gain %.4f .. %.4f)",
                   rate.fs, lowestGain, highestGain);
        CHECK_MSG (worstLink <= 4e-7, "fs %g: the channels' gains differ by %.3g", rate.fs, worstLink);

        // lastBoostDb() over blocks: the largest per-sample boost of the block, read from the probe.
        lift.reset();
        Audio again = in;
        int pos = 0, wrong = 0;
        std::mt19937 rng (412);
        while (pos < numSamples (in))
        {
            const int n = std::min (numSamples (in) - pos, 1 + static_cast<int> (rng() % 300u));
            processInPlace (lift, again, pos, n);
            double largest = 0.0;
            for (int i = pos; i < pos + n; ++i)
                largest = std::max (largest, 20.0 * std::log10 (static_cast<double> (again[1][i]) / static_cast<double> (probe)));
            if (pos >= rate.lookahead && ! (std::abs (static_cast<double> (lift.lastBoostDb()) - largest) <= 2e-5))
                ++wrong;
            pos += n;
        }
        CHECK_MSG (wrong == 0, "fs %g: lastBoostDb() is not the largest boost of the block in %d blocks", rate.fs, wrong);
    }
}

//======================================================================================================
// Look-ahead: the lift is out of the way before a burst reaches the output

void testLookahead()
{
    const LiftTuning tuning;

    for (const Rate& rate : kRates)
        for (int variant = 0; variant < 3; ++variant)
        {
            const float amount = variant == 1 ? 4.0f : 10.0f;
            const float burstAmp = variant == 2 ? 0.5f : 1.0f;      // at the ceiling, or 6 dB below it
            const int la = rate.lookahead;
            const int n0 = toSamples (0.1, rate.fs), burst = toSamples (0.005, rate.fs);
            const Audio in = bedWithBurst (n0 + burst + toSamples (0.1, rate.fs), 1, kBed, n0, burst, burstAmp);

            Lift lift = makeLift (rate.fs, 1, tuning, true, amount);
            const Audio out = runRandom (lift, in, kMaxBlock, 500);

            const double a = static_cast<double> (amount);
            const double target = a * refTaper (20.0 * std::log10 (static_cast<double> (burstAmp)), tuning);
            const double step = std::exp (-1.0 / (static_cast<double> (tuning.attackSec) * rate.fs));    // attack, one sample

            // Until the burst enters the delay the bed has the full lift.
            const double before = appliedDb (in, out, 0, n0 - 1, la);
            CHECK_NEAR (before, a, 1e-3);

            // While the burst travels through the delay the boost falls, sample by sample.
            bool falling = true;
            for (int i = n0; i < n0 + la; ++i)
                falling = falling && appliedDb (in, out, 0, i, la) < appliedDb (in, out, 0, i - 1, la);
            CHECK_MSG (falling, "fs %g: the boost does not fall during the look-ahead", rate.fs);

            // Where the burst starts at the output, the boost is within 1 dB of its target, at the
            // value la + 1 attack steps leave.
            const double atBurst = appliedDb (in, out, 0, n0 + la, la);
            CHECK_MSG (atBurst - target <= 1.0 && atBurst >= target - 1e-6, "fs %g, amount %g: %.4f dB at the burst, target %.4f dB",
                       rate.fs, a, atBurst, target);
            CHECK_NEAR (atBurst, target + (a - target) * std::pow (step, la + 1), 1e-3);

            // And it stays there for the rest of the burst.
            double worst = 0.0;
            for (int i = n0 + la; i < n0 + la + burst; ++i)
                worst = std::max (worst, appliedDb (in, out, 0, i, la) - target);
            CHECK_MSG (worst <= 1.0, "fs %g: up to %.4f dB above the target during the burst", rate.fs, worst);
        }
}

//======================================================================================================
// Programme-dependent release

/** Seconds from the end of a burst (at the output) until `fraction` of the lift is back on the bed. */
double measuredRecovery (double fs, double burstSec, float amountDb, const LiftTuning& t, double fraction = 0.5)
{
    const int la = toSamples (t.lookaheadSec, fs);
    const int n0 = toSamples (0.05, fs), burst = toSamples (burstSec, fs);
    const Audio in = bedWithBurst (n0 + burst + toSamples (0.8, fs), 1, kBed, n0, burst, 1.0f);
    Lift lift = makeLift (fs, 1, t, true, amountDb);
    const Audio out = runRandom (lift, in, kMaxBlock, 600);

    const int start = n0 + burst + la;      // the first bed sample after the burst, at the output
    for (int i = start; i < numSamples (in); ++i)
        if (appliedDb (in, out, 0, i, la) >= fraction * static_cast<double> (amountDb))
            return (i - start) / fs;
    return -1.0;
}

/** The same time from the differential equations behind the dynamics. The detector reads "loud" for
    the burst plus the look-ahead. In that time the sustain measure rises to s0 and the lift falls to
    g0 of the amount. Afterwards the sustain measure decays as s0 exp (-t / sustain) and the missing
    lift shrinks at the rate 1/fast + s (1/slow - 1/fast), which integrates in closed form. */
double predictedRecovery (double loudSec, const LiftTuning& t)
{
    const double fast = 1.0 / t.releaseFastSec, slow = 1.0 / t.releaseSlowSec, sustainSec = t.sustainSec;
    const double s0 = 1.0 - std::exp (-loudSec / sustainSec);
    const double g0 = std::exp (-loudSec / t.attackSec);
    const auto shareAt = [&] (double time)
    {
        const double integral = fast * time + (slow - fast) * s0 * sustainSec * (1.0 - std::exp (-time / sustainSec));
        return 1.0 - (1.0 - g0) * std::exp (-integral);
    };

    double lo = 0.0, hi = 5.0;
    for (int i = 0; i < 80; ++i)
    {
        const double mid = 0.5 * (lo + hi);
        (shareAt (mid) < 0.5 ? lo : hi) = mid;
    }
    return hi;
}

void testProgrammeDependentRelease()
{
    const LiftTuning tuning;

    for (double fs : { 48000.0, 96000.0 })
    {
        const double la = tuning.lookaheadSec;
        const double shortTime = measuredRecovery (fs, 0.005, 10.0f, tuning);
        const double longTime = measuredRecovery (fs, 1.0, 10.0f, tuning);
        const double shortExpected = predictedRecovery (0.005 + la, tuning);      // about 36 ms
        const double longExpected = predictedRecovery (1.0 + la, tuning);         // about 88 ms

        CHECK_MSG (shortTime > 0.0 && longTime > 0.0, "fs %g: the lift does not come back", fs);
        CHECK_MSG (std::abs (shortTime - shortExpected) <= 0.02 * shortExpected, "fs %g: half the lift back %.2f ms after a 5 ms burst, expected %.2f ms",
                   fs, 1000.0 * shortTime, 1000.0 * shortExpected);
        CHECK_MSG (std::abs (longTime - longExpected) <= 0.02 * longExpected, "fs %g: half the lift back %.2f ms after a 1 s burst, expected %.2f ms",
                   fs, 1000.0 * longTime, 1000.0 * longExpected);
        CHECK_MSG (longTime >= 2.0 * shortTime, "fs %g: %.2f ms after a long burst is not twice %.2f ms after a short one",
                   fs, 1000.0 * longTime, 1000.0 * shortTime);

        // The amount scales the lift, not its timing.
        CHECK_NEAR (measuredRecovery (fs, 0.005, 3.0f, tuning), shortTime, 1.5 / fs);
    }

    // The two release times are what separates the cases: made equal, the history no longer matters.
    LiftTuning same;
    same.releaseSlowSec = same.releaseFastSec;
    const double shortTime = measuredRecovery (48000.0, 0.005, 10.0f, same);
    const double longTime = measuredRecovery (48000.0, 1.0, 10.0f, same);
    CHECK_NEAR (shortTime, 0.05 * std::log (2.0), 0.001);      // one release: ln 2 time constants to the half-way point
    CHECK_NEAR (longTime, shortTime, 0.0005);
}

//======================================================================================================
// Channels

void testChannels()
{
    const LiftTuning tuning;
    const double fs = 48000.0;
    const int la = 240;

    // Independent programme on both channels: every sample pair got one gain.
    {
        const Audio in = programme (toSamples (1.0, fs), 2, fs, 700);
        Lift lift = makeLift (fs, 2, tuning, true, 8.0f);
        const Audio out = runRandom (lift, in, kMaxBlock, 701);
        double worst = 0.0;
        int compared = 0;
        for (int i = la; i < numSamples (in); ++i)
        {
            const double x0 = in[0][i - la], x1 = in[1][i - la];
            if (std::abs (x0) < 1e-6 || std::abs (x1) < 1e-6)
                continue;
            const double g0 = out[0][i] / x0, g1 = out[1][i] / x1;
            worst = std::max (worst, std::abs (g0 - g1) / g0);
            ++compared;
        }
        CHECK_MSG (worst <= 3e-7, "the channels' gains differ by %.3g", worst);
        CHECK (compared > numSamples (in) / 2);

        // Swapping the inputs swaps the outputs: neither channel is special to the detector.
        const Audio swappedIn { in[1], in[0] };
        Lift other = makeLift (fs, 2, tuning, true, 8.0f);
        const Audio swappedOut = runRandom (other, swappedIn, kMaxBlock, 702);
        CHECK (sameBits (Audio { swappedOut[1], swappedOut[0] }, out));

        // Two identical channels are the mono case twice.
        const Audio monoIn { in[0] };
        Lift mono = makeLift (fs, 1, tuning, true, 8.0f);
        const Audio monoOut = run (mono, monoIn);
        Lift dual = makeLift (fs, 2, tuning, true, 8.0f);
        const Audio dualOut = run (dual, Audio { in[0], in[0] });
        CHECK (sameBits (Audio { dualOut[0] }, monoOut));
        CHECK (sameBits (Audio { dualOut[1] }, monoOut));
    }

    // A burst on one channel only turns the other, quiet, channel down with it, look-ahead included.
    for (int loudCh : { 0, 1 })
    {
        const int n0 = toSamples (0.1, fs), burst = toSamples (0.005, fs);
        Audio in = constant (n0 + burst + toSamples (0.1, fs), 2, kBed);
        for (int k = 0; k < burst; ++k)
            in[loudCh][n0 + k] = -1.0f;
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio out = runRandom (lift, in, kMaxBlock, 703);

        const int quietCh = 1 - loudCh;
        const double expected = 10.0 * std::exp (-(la + 1) / (static_cast<double> (tuning.attackSec) * fs));
        CHECK_NEAR (appliedDb (in, out, quietCh, n0 - 1, la), 10.0, 1e-3);
        CHECK_NEAR (appliedDb (in, out, quietCh, n0 + la, la), expected, 1e-3);
        CHECK_NEAR (appliedDb (in, out, loudCh, n0 + la, la), expected, 1e-3);
    }

    // More channels than the engine has are not touched, and a mono instance reads only channel 0.
    {
        const Audio in = programme (toSamples (0.1, fs), 2, fs, 704);
        Lift lift = makeLift (fs, 1, tuning, true, 10.0f);
        const Audio out = run (lift, in);
        CHECK (sameBits (Audio { out[1] }, Audio { in[1] }));
        Lift mono = makeLift (fs, 1, tuning, true, 10.0f);
        CHECK (sameBits (Audio { out[0] }, run (mono, Audio { in[0] })));

        Lift many;
        many.prepare (fs, 7, kMaxBlock, tuning);    // limited to kMaxChannels
        many.setParams (true, 10.0f);
        Lift two = makeLift (fs, 2, tuning, true, 10.0f);
        CHECK (sameBits (run (many, in), run (two, in)));
    }
}

//======================================================================================================
// Block-size invariance

struct Change { double atSec; bool on; float amountDb; };

/** Runs `in` with the settings changing at fixed sample positions. The split into blocks between two
    changes is up to `mode`: 0 = blocks of kMaxBlock, 1 = single samples, otherwise random with that seed. */
Audio runSchedule (Lift& lift, const Audio& in, double fs, const std::vector<Change>& schedule, uint32_t mode)
{
    Audio out = in;
    for (size_t s = 0; s < schedule.size(); ++s)
    {
        const int begin = toSamples (schedule[s].atSec, fs);
        const int end = s + 1 < schedule.size() ? toSamples (schedule[s + 1].atSec, fs) : numSamples (in);
        lift.setParams (schedule[s].on, schedule[s].amountDb);

        if (mode <= 1)
        {
            const int block = mode == 0 ? kMaxBlock : 1;
            for (int pos = begin; pos < end; pos += block)
                processInPlace (lift, out, pos, std::min (block, end - pos));
        }
        else
        {
            testutil::forRandomBlocks (end - begin, kMaxBlock, mode + static_cast<uint32_t> (s), [&] (int offset, int n)
            {
                processInPlace (lift, out, begin + offset, n);
            });
        }
    }
    return out;
}

void testBlockSizeInvariance()
{
    const LiftTuning tuning;
    uint32_t seed = 800;

    // Constant settings, every rate, mono and stereo.
    for (const Rate& rate : kRates)
        for (int numCh : { 1, 2 })
        {
            const Audio in = programme (toSamples (0.3, rate.fs), numCh, rate.fs, ++seed);
            Lift lift = makeLift (rate.fs, numCh, tuning, true, 7.0f);
            const Audio whole = run (lift, in);

            lift.reset();
            CHECK_MSG (sameBits (run (lift, in, 1), whole), "fs %g, %d ch: single samples differ", rate.fs, numCh);

            for (int maxBlock : { 7, 64, kMaxBlock })
            {
                lift.reset();
                CHECK_MSG (sameBits (runRandom (lift, in, maxBlock, seed + static_cast<uint32_t> (maxBlock)), whole),
                           "fs %g, %d ch: output depends on the block size (max %d)", rate.fs, numCh, maxBlock);
            }
        }

    // Settings that change while running: switching, amount steps, a switch in the middle of a fade.
    const std::vector<Change> schedule = {
        { 0.0, true, 6.0f },    { 0.04, true, 9.5f },   { 0.09, false, 9.5f },  { 0.12, true, 2.0f },
        { 0.2, true, 0.0f },    { 0.26, false, 5.0f },  { 0.3, true, 10.0f },   { 0.305, false, 10.0f },
        { 0.31, true, 10.0f },  { 0.38, true, 1.0f },
    };
    for (double fs : { 44100.0, 192000.0 })
        for (int numCh : { 1, 2 })
        {
            const Audio in = programme (toSamples (0.5, fs), numCh, fs, ++seed);
            Lift lift = makeLift (fs, numCh, tuning, false, 0.0f);
            const Audio whole = runSchedule (lift, in, fs, schedule, 0);
            lift.reset();
            CHECK_MSG (sameBits (runSchedule (lift, in, fs, schedule, 1), whole), "fs %g, %d ch: single samples differ with changing settings", fs, numCh);
            lift.reset();
            CHECK_MSG (sameBits (runSchedule (lift, in, fs, schedule, 900), whole), "fs %g, %d ch: random blocks differ with changing settings", fs, numCh);
            lift.reset();
            CHECK_MSG (sameBits (runSchedule (lift, in, fs, schedule, 901), whole), "fs %g, %d ch: random blocks differ with changing settings", fs, numCh);

            // The schedule really does something: it is neither the delay nor the steady lift.
            CHECK (! sameBits (whole, delayed (in, toSamples (tuning.lookaheadSec, fs))));
        }
}

//======================================================================================================
// Quick release: a part of the lift that comes back at releaseQuickSec, whatever came before

void testQuickRelease()
{
    const double fs = 48000.0;

    // quickShare 0 is the lift with one release state: the quick follower, whatever its time, has no
    // effect on a single bit, with the default and with a programme-dependent tuning.
    {
        LiftTuning other;
        other.releaseFastSec = 0.197f; other.releaseSlowSec = 0.43f; other.sustainSec = 0.171f; other.attackSec = 0.00068f;
        const Audio in = programme (toSamples (0.8, fs), 2, fs, 1700);
        for (const LiftTuning& base : { LiftTuning {}, other })
        {
            Lift plain = makeLift (fs, 2, base, true, 10.0f);
            const Audio expected = run (plain, in);
            for (float quickSec : { 0.0f, 0.001f, 0.3f, 5.0f })
            {
                LiftTuning t = base;
                t.releaseQuickSec = quickSec;
                Lift lift = makeLift (fs, 2, t, true, 10.0f);
                CHECK_MSG (sameBits (runRandom (lift, in, kMaxBlock, 1701), expected), "quickShare 0, releaseQuickSec %g: output changed",
                           static_cast<double> (quickSec));
            }
            for (float notAShare : { -0.5f, std::numeric_limits<float>::quiet_NaN() })     // read as 0
            {
                LiftTuning t = base;
                t.quickShare = notAShare;
                Lift lift = makeLift (fs, 2, t, true, 10.0f);
                CHECK_MSG (sameBits (run (lift, in), expected), "quickShare %g is not read as 0", static_cast<double> (notAShare));
            }
        }
    }

    // Two stages after a short burst. The main part is made slow and history-free (fast = slow = 1 s),
    // so the recovery has a closed form: both followers fall to g0 during the burst plus look-ahead and
    // then return exponentially, share (t) = q (1 - (1 - g0) e^(-t / quick)) + (1 - q) (1 - (1 - g0) e^(-t / main)).
    {
        LiftTuning t;
        t.releaseFastSec = t.releaseSlowSec = 1.0f;
        t.quickShare = 0.3f;
        t.releaseQuickSec = 0.02f;
        const double burstSec = 0.005, q = t.quickShare, tq = t.releaseQuickSec, tm = t.releaseFastSec;
        const double g0 = std::exp (-(burstSec + t.lookaheadSec) / t.attackSec);
        const auto shareAt = [&] (double time)
        {
            return q * (1.0 - (1.0 - g0) * std::exp (-time / tq)) + (1.0 - q) * (1.0 - (1.0 - g0) * std::exp (-time / tm));
        };
        double lo = 0.0, hi = 5.0;
        for (int i = 0; i < 80; ++i)
        {
            const double mid = 0.5 * (lo + hi);
            (shareAt (mid) < 0.3 ? lo : hi) = mid;
        }
        const double expected = hi;     // about 47 ms

        const double measured = measuredRecovery (fs, burstSec, 10.0f, t, 0.3);
        CHECK_MSG (std::abs (measured - expected) <= 0.02 * expected, "30 %% of the lift back after %.2f ms, expected %.2f ms",
                   1000.0 * measured, 1000.0 * expected);
        CHECK_MSG (measured > 0.0 && measured <= 3.0 * tq, "30 %% of the lift back after %.2f ms, not within 3 x releaseQuickSec",
                   1000.0 * measured);

        // Without the quick part the same tuning takes main x ln ((1 - g0) / 0.7), about 350 ms.
        LiftTuning one = t;
        one.quickShare = 0.0f;
        CHECK_NEAR (measuredRecovery (fs, burstSec, 10.0f, one, 0.3), tm * std::log ((1.0 - g0) / 0.7), 0.001);

        // The quick time sets the first stage: twice as long, about twice as late.
        LiftTuning slower = t;
        slower.releaseQuickSec = 0.04f;
        const double slowerTime = measuredRecovery (fs, burstSec, 10.0f, slower, 0.1);
        const double firstTime = measuredRecovery (fs, burstSec, 10.0f, t, 0.1);
        CHECK_MSG (slowerTime > 1.8 * firstTime && slowerTime < 2.2 * firstTime, "first 10 %%: %.2f ms with 20 ms, %.2f ms with 40 ms",
                   1000.0 * firstTime, 1000.0 * slowerTime);
    }

    // With a programme-dependent main release the first dB comes back within a few releaseQuickSec.
    {
        LiftTuning t;
        t.releaseFastSec = 0.197f; t.releaseSlowSec = 0.43f; t.sustainSec = 0.171f;
        LiftTuning quick = t;
        quick.quickShare = 0.3f;
        const double oneStage = measuredRecovery (fs, 0.005, 10.0f, t, 0.1);
        const double twoStage = measuredRecovery (fs, 0.005, 10.0f, quick, 0.1);
        CHECK_MSG (twoStage > 0.0 && twoStage <= 3.0 * quick.releaseQuickSec && oneStage > 2.0 * twoStage,
                   "first dB back after %.2f ms with quickShare 0.3, %.2f ms without", 1000.0 * twoStage, 1000.0 * oneStage);
    }

    // Bounds: the boost stays within 0 .. amount and is what the reference gives, sample by sample.
    for (float share : { 0.3f, 1.0f, 7.0f })     // 7 is limited to 1
    {
        LiftTuning t;
        t.quickShare = share;
        t.releaseQuickSec = 0.005f;
        const float amount = 9.0f;
        const Audio in = programme (toSamples (1.5, fs), 1, fs, 1710);
        LiftTuning limited = t;
        limited.quickShare = std::min (share, 1.0f);
        const Reference ref = reference (in, fs, amount, limited);
        Lift lift = makeLift (fs, 1, t, true, amount);

        Audio out = in;
        float lowest = 1.0e9f, highest = -1.0e9f;
        double worst = 0.0;
        for (int i = 0; i < numSamples (in); ++i)
        {
            processInPlace (lift, out, i, 1);
            const float b = lift.lastBoostDb();
            lowest = std::min (lowest, b);
            highest = std::max (highest, b);
            worst = std::max (worst, std::abs (static_cast<double> (b) - ref.boostDb[i]));
        }
        CHECK_MSG (lowest >= 0.0f && highest <= amount, "quickShare %g: boost %g .. %.9g dB", static_cast<double> (share),
                   static_cast<double> (lowest), static_cast<double> (highest));
        CHECK_MSG (highest > 0.9f * amount && lowest < 0.1f, "quickShare %g: the programme does not exercise the range", static_cast<double> (share));
        CHECK_MSG (worst <= kBoostToleranceDb, "quickShare %g: boost differs from the reference by %.3g dB", static_cast<double> (share), worst);
        CHECK (maxRelativeError (out, ref.out) <= kReferenceTolerance);
    }

    // Block-size invariance, with constant and with changing settings.
    {
        LiftTuning t;
        t.quickShare = 0.3f;
        for (int numCh : { 1, 2 })
        {
            const Audio in = programme (toSamples (0.5, fs), numCh, fs, 1720u + static_cast<uint32_t> (numCh));
            Lift lift = makeLift (fs, numCh, t, true, 8.0f);
            const Audio whole = run (lift, in);
            lift.reset();
            CHECK_MSG (sameBits (run (lift, in, 1), whole), "quickShare 0.3, %d ch: single samples differ", numCh);
            for (int maxBlock : { 7, 64, kMaxBlock })
            {
                lift.reset();
                CHECK_MSG (sameBits (runRandom (lift, in, maxBlock, 1730u + static_cast<uint32_t> (maxBlock)), whole),
                           "quickShare 0.3, %d ch: output depends on the block size (max %d)", numCh, maxBlock);
            }

            const std::vector<Change> schedule = { { 0.0, true, 6.0f }, { 0.1, false, 6.0f }, { 0.15, true, 10.0f }, { 0.3, true, 2.0f } };
            Lift changing = makeLift (fs, numCh, t, false, 0.0f);
            const Audio expected = runSchedule (changing, in, fs, schedule, 0);
            changing.reset();
            CHECK (sameBits (runSchedule (changing, in, fs, schedule, 1), expected));
            changing.reset();
            CHECK (sameBits (runSchedule (changing, in, fs, schedule, 1740), expected));
        }
    }
}

//======================================================================================================
// Cut: with cutShare > 0 loud material is cut as well, the cut eases while the level stays loud and
// comes back when it drops

LiftTuning cutTuning()
{
    LiftTuning t;
    t.cutShare = 0.5f;
    t.cutRangeDb = 4.0f;
    t.cutEase = 0.6f;
    t.cutEaseSec = 0.03f;
    return t;
}

void testCut()
{
    const double fs = 48000.0;
    const float nan = std::numeric_limits<float>::quiet_NaN();

    // cutShare 0 (the default) is the lift that only boosts: whatever the other cut fields hold, not a
    // bit changes, also with the quick part. A share that is not one reads as 0.
    {
        LiftTuning quick;
        quick.quickShare = 0.3f;
        const Audio in = programme (toSamples (0.8, fs), 2, fs, 1800);
        for (const LiftTuning& base : { LiftTuning {}, quick })
        {
            Lift plain = makeLift (fs, 2, base, true, 10.0f);
            const Audio expected = run (plain, in);
            for (int variant = 0; variant < 5; ++variant)
            {
                LiftTuning t = base;
                if (variant == 0) { t.cutRangeDb = 0.0f; t.cutEase = 1.0f; t.cutEaseSec = 0.0f; }
                if (variant == 1) { t.cutRangeDb = 30.0f; t.cutEase = 0.5f; t.cutEaseSec = 2.0f; }
                if (variant == 2) t.cutShare = -0.5f;
                if (variant == 3) t.cutShare = nan;
                if (variant == 4) { t.cutRangeDb = nan; t.cutEase = nan; t.cutEaseSec = nan; }
                Lift lift = makeLift (fs, 2, t, true, 10.0f);
                CHECK_MSG (sameBits (runRandom (lift, in, kMaxBlock, 1801), expected), "cutShare 0, variant %d: output changed", variant);
            }
        }
        LiftTuning t;
        t.cutRangeDb = 0.0f; t.cutEase = 1.0f;
        bool same = true;
        for (int step = 0; step <= 1136; ++step)
        {
            const float level = -130.0f + 0.125f * static_cast<float> (step);
            same = same && Lift::staticGainDb (level, 7.0f, t) == Lift::staticGainDb (level, 7.0f, LiftTuning {});
        }
        CHECK_MSG (same, "cutShare 0: staticGainDb changed");
    }

    // Static curve. The default taper ends at -1 dB; with a 6 dB range the cut part is 1/2 half way
    // (+2 dB) and 0.5 - 0.5 cos (pi/4) = 0.1464466 a quarter of the way (+0.5 dB).
    {
        LiftTuning t;
        t.cutShare = 0.4f;
        CHECK (Lift::staticGainDb (-1.0f, 10.0f, t) == 0.0f);       // taper and cut meet at noneAboveDb
        CHECK_NEAR (Lift::staticGainDb (2.0f, 10.0f, t), -2.0, 2e-5);
        CHECK_NEAR (Lift::staticGainDb (0.5f, 10.0f, t), -0.585786, 2e-5);
        for (float level : { 5.0f, 6.0f, 12.0f, 120.0f })
            CHECK_NEAR (Lift::staticGainDb (level, 10.0f, t), -4.0, 1e-6);
        CHECK_NEAR (Lift::staticGainDb (12.0f, 3.0f, t), -1.2, 1e-6);    // a share of the amount
        CHECK (Lift::staticGainDb (12.0f, 0.0f, t) == 0.0f);
        CHECK (Lift::staticGainDb (-10.5f, 10.0f, t) == Lift::staticGainDb (-10.5f, 10.0f, LiftTuning {}));

        // A steady level leaves the ease measure at the cut part c: the gain is -A d c (1 - e c).
        t.cutEase = 0.5f;
        CHECK_NEAR (Lift::staticGainDb (2.0f, 10.0f, t), -1.5, 2e-5);
        CHECK_NEAR (Lift::staticGainDb (12.0f, 10.0f, t), -2.0, 1e-6);
        LiftTuning step = t;
        step.cutRangeDb = 0.0f;
        CHECK (Lift::staticGainDb (-1.0f, 10.0f, step) == 0.0f);
        CHECK_NEAR (Lift::staticGainDb (-0.99f, 10.0f, step), -2.0, 1e-6);

        // Sweeps: equal to the closed form, within -d A .. A, and continuous where the range is positive.
        LiftTuning big = t;
        big.cutShare = 3.0f;    // limited to 1
        for (const LiftTuning& u : { t, cutTuning(), big })
            for (float amount : { 0.5f, 10.0f })
            {
                const double d = refShare (u.cutShare), e = refShare (u.cutEase);
                double worst = 0.0, largestStep = 0.0;
                bool bounded = true;
                float previous = Lift::staticGainDb (-130.0f, amount, u);
                for (int k = 0; k <= 1136; ++k)
                {
                    const float level = -130.0f + 0.125f * static_cast<float> (k);
                    const float g = Lift::staticGainDb (level, amount, u);
                    const double c = refCut (level, u), target = refTaper (level, u) - d * c;
                    const double expected = amount * (target < 0.0 ? target * (1.0 - e * c) : target);
                    worst = std::max (worst, std::abs (static_cast<double> (g) - expected));
                    bounded = bounded && g >= -d * amount - 1e-6 && g <= amount;
                    largestStep = std::max (largestStep, std::abs (static_cast<double> (g - previous)));
                    previous = g;
                }
                CHECK_MSG (worst <= 2e-5, "cut closed form: off by %.3g dB", worst);
                CHECK (bounded);
                CHECK_MSG (largestStep <= 0.25 * amount, "cut curve jumps by %.3g dB in a 1/8 dB step", largestStep);
            }
    }

    // Steady loud constants settle to staticGainDb (an exact level, so within 1e-3 dB), with and
    // without the ease. The cut scales with the amount.
    for (float ease : { 0.0f, 0.6f })
        for (double levelDb : { 0.0, 1.0, 2.0, 3.5, 12.0 })
            for (float amount : { 10.0f, 4.0f })
            {
                LiftTuning t = cutTuning();
                t.cutEase = ease;
                const float amp = static_cast<float> (std::pow (10.0, levelDb / 20.0));
                const double exact = 20.0 * std::log10 (static_cast<double> (amp));
                const Audio in = constant (toSamples (0.6, fs), 2, -amp);
                Lift lift = makeLift (fs, 2, t, true, amount);
                const Audio out = runRandom (lift, in, kMaxBlock, 1802);
                const double measured = appliedDb (in, out, 1, numSamples (in) - 1, 240);
                const double expected = Lift::staticGainDb (static_cast<float> (exact), amount, t);
                CHECK_MSG (std::abs (measured - expected) <= 1e-3, "ease %g, constant at %g dB, amount %g: %.5f dB, staticGainDb %.5f dB",
                           static_cast<double> (ease), levelDb, static_cast<double> (amount), measured, expected);
                CHECK_MSG (expected < -0.1, "constant at %g dB is not cut (%.4f dB)", levelDb, expected);
                CHECK (lift.lastBoostDb() == 0.0f);     // no boost anywhere in a cut block
            }

    // Against the reference, sample by sample, with the bounds: -cutShare x amount <= boost <= amount.
    // lastBoostDb() is the largest boost of the block, or 0 when the whole block was cut.
    {
        LiftTuning quick = cutTuning();
        quick.quickShare = 0.4f; quick.releaseQuickSec = 0.01f;
        LiftTuning hard = cutTuning();
        hard.cutShare = 1.0f; hard.cutRangeDb = 0.0f; hard.cutEase = 0.0f;
        uint32_t seed = 1810;
        for (const LiftTuning& t : { cutTuning(), quick, hard })
            for (int numCh : { 1, 2 })
                for (float amount : { 10.0f, 3.3f })
                {
                    Audio in = programme (toSamples (1.0, fs), numCh, fs, ++seed);
                    for (int i = toSamples (0.5, fs); i < toSamples (0.53, fs); ++i)     // one sure loud passage, +4 dB
                        in[0][i] = (i & 1) != 0 ? -1.6f : 1.6f;
                    const Reference ref = reference (in, fs, amount, t);
                    Lift lift = makeLift (fs, numCh, t, true, amount);
                    int wrongMeter = 0;
                    const Audio out = runRandom (lift, in, kMaxBlock, seed, [&] (int offset, int n)
                    {
                        const double largest = *std::max_element (ref.boostDb.begin() + offset, ref.boostDb.begin() + offset + n);
                        if (! (std::abs (static_cast<double> (lift.lastBoostDb()) - std::max (largest, 0.0)) <= kBoostToleranceDb))
                            ++wrongMeter;
                    });
                    const double error = maxRelativeError (out, ref.out);
                    const auto [lo, hi] = std::minmax_element (ref.boostDb.begin(), ref.boostDb.end());
                    const double d = refShare (t.cutShare) * amount;
                    CHECK_MSG (error <= kReferenceTolerance, "cut %g, %d ch, amount %g: differs from the reference by %.3g",
                               static_cast<double> (t.cutShare), numCh, static_cast<double> (amount), error);
                    CHECK_MSG (wrongMeter == 0, "cut: lastBoostDb() wrong in %d blocks", wrongMeter);
                    CHECK_MSG (*lo >= -d - 1e-9 && *hi <= amount, "cut: boost %g .. %g dB", *lo, *hi);
                    CHECK_MSG (*lo < -0.8 * d * (1.0 - refShare (t.cutEase)) && *hi > 0.9 * amount,
                               "cut %g, ease %g, quick %g, %d ch, amount %g: the programme does not exercise the range (%g .. %g dB)",
                               static_cast<double> (t.cutShare), static_cast<double> (t.cutEase), static_cast<double> (t.quickShare), numCh,
                               static_cast<double> (amount), *lo, *hi);
                }
    }

    // Around a loud burst: the bed is cut before the burst arrives (look-ahead), the cut eases while the
    // burst lasts and deepens again after it, before the release brings the boost back. Instant attack
    // and a history-free 1 s release give a closed form: with c = the ease coefficient and n the number
    // of loud samples so far, ease = 1 - (1 - c)^n, and after the burst ease decays as (1 - c)^k while the
    // share returns as 1 - (1 + d)(1 - r)^k. The gain is A x share x (1 - e x ease) while the share is < 0.
    {
        LiftTuning t = cutTuning();
        t.attackSec = 0.0f;
        t.releaseFastSec = t.releaseSlowSec = 1.0f;
        const int la = 240, n0 = toSamples (0.1, fs), burst = toSamples (0.1, fs);
        const Audio in = bedWithBurst (n0 + burst + toSamples (0.3, fs), 1, kBed, n0, burst, 2.0f);     // +6 dB
        const double a = 10.0, d = t.cutShare;
        const double c = static_cast<double> (onePoleCoeff (t.cutEaseSec, fs)), r = static_cast<double> (onePoleCoeff (1.0, fs));

        for (float easeShare : { 0.6f, 0.0f })
        {
            LiftTuning u = t;
            u.cutEase = easeShare;
            const double eu = easeShare;
            Lift lift = makeLift (fs, 1, u, true, 10.0f);
            const Audio out = runRandom (lift, in, kMaxBlock, 1820);

            const auto closedDb = [&] (int i)
            {
                const int end = n0 + burst - 1 + la;                    // the last output sample of the burst
                if (i < n0)
                    return a;
                if (i <= end)
                    return -a * d * (1.0 - eu * (1.0 - std::pow (1.0 - c, i - n0 + 1)));
                const int k = i - end;
                const double easeNow = (1.0 - std::pow (1.0 - c, burst + la)) * std::pow (1.0 - c, k);
                const double share = 1.0 - (1.0 + d) * std::pow (1.0 - r, k);
                return a * (share < 0.0 ? share * (1.0 - eu * easeNow) : share);
            };

            double worst = 0.0;
            for (int i = n0 - 10; i < numSamples (in); ++i)
                worst = std::max (worst, std::abs (appliedDb (in, out, 0, i, la) - closedDb (i)));
            CHECK_MSG (worst <= 2e-4, "ease %g: burst gain off the closed form by %.3g dB", eu, worst);

            // The shape itself.
            const int arrive = n0 + la, end = n0 + burst - 1 + la;
            const double atArrival = appliedDb (in, out, 0, arrive, la), atEnd = appliedDb (in, out, 0, end, la);
            double deepestAfter = 0.0;
            int deepestAt = end;
            for (int i = end + 1; i < end + toSamples (0.2, fs); ++i)
                if (appliedDb (in, out, 0, i, la) < deepestAfter)
                {
                    deepestAfter = appliedDb (in, out, 0, i, la);
                    deepestAt = i;
                }
            CHECK_MSG (appliedDb (in, out, 0, n0 - 1, la) > 9.99 && appliedDb (in, out, 0, n0, la) < -0.8 * a * d,
                       "ease %g: the cut does not start a look-ahead before the burst", eu);
            if (eu > 0.0)
            {
                CHECK_MSG (atArrival < atEnd - 1.0, "the cut does not ease during the burst (%.3f dB at arrival, %.3f dB at the end)", atArrival, atEnd);
                CHECK_MSG (deepestAfter < atEnd - 1.0 && deepestAt > end + toSamples (0.01, fs),
                           "no dip after the burst (%.3f dB at the end, deepest %.3f dB %.1f ms later)", atEnd, deepestAfter,
                           1000.0 * (deepestAt - end) / fs);
            }
            else
            {
                CHECK_NEAR (atArrival, atEnd, 1e-9);
                CHECK_MSG (deepestAt == end + 1, "without the ease the cut only releases after the burst");
            }
        }
    }

    // Off and amount 0 stay an exact delay with a cut; switching and amount changes are block-size invariant.
    {
        const LiftTuning t = cutTuning();
        const Audio in = awkward (toSamples (0.3, fs), 2, fs, 1830);
        Lift off = makeLift (fs, 2, t, false, 10.0f);
        CHECK (sameBits (runRandom (off, in, kMaxBlock, 1831), delayed (in, 240)));
        Lift zero = makeLift (fs, 2, t, true, 0.0f);
        CHECK (sameBits (runRandom (zero, in, kMaxBlock, 1832), delayed (in, 240)));

        const Audio prog = programme (toSamples (0.6, fs), 2, fs, 1833);
        const std::vector<Change> schedule = { { 0.0, true, 6.0f }, { 0.1, false, 6.0f }, { 0.15, true, 10.0f }, { 0.3, true, 2.0f } };
        Lift changing = makeLift (fs, 2, t, false, 0.0f);
        const Audio expected = runSchedule (changing, prog, fs, schedule, 0);
        changing.reset();
        CHECK (sameBits (runSchedule (changing, prog, fs, schedule, 1), expected));
        changing.reset();
        CHECK (sameBits (runSchedule (changing, prog, fs, schedule, 1834), expected));
        CHECK (allFinite (expected));
    }
}

//======================================================================================================
// Real-time safety

void testNoAllocation()
{
    const LiftTuning tuning;

    for (double fs : { 44100.0, 192000.0 })
        for (int numCh : { 1, 2 })
        {
            // Programme, then a slow decay that ends in a new peak: the longest job the peak hold can get.
            Audio in = programme (toSamples (0.4, fs), numCh, fs, 1000);
            const int n = numSamples (in), decayStart = n / 2, decayLength = toSamples (0.02, fs);
            for (auto& ch : in)
            {
                float v = 0.9f;
                for (int i = 0; i < decayLength; ++i, v *= 0.9995f)
                    ch[decayStart + i] = v;
                ch[decayStart + decayLength] = 1.0f;
            }

            Lift lift;
            lift.prepare (fs, numCh, kMaxBlock, tuning);

            long allocs = 0;
            float sink = 0.0f;
            const bool onStates[] = { true, false, true, true, false };
            const float amounts[] = { 10.0f, 10.0f, 3.0f, 0.0f, 7.0f };
            for (int pass = 0; pass < 5; ++pass)
            {
                {
                    AllocGuard guard;
                    if (pass == 3)
                        lift.reset();
                    lift.setParams (onStates[pass], amounts[pass]);
                    sink += static_cast<float> (lift.latency()) + lift.lastBoostDb() + Lift::staticGainDb (-12.0f, 5.0f, tuning);
                    allocs += guard.count();
                }
                const Audio out = runRandom (lift, in, pass == 4 ? 1 : kMaxBlock, 1001u + static_cast<uint32_t> (pass), {}, &allocs);
                sink += out[0][static_cast<size_t> (n - 1)];
            }
            CHECK_MSG (allocs == 0, "fs %g, %d ch: %ld allocations on the audio thread", fs, numCh, allocs);
            CHECK (std::isfinite (sink));
        }
}

//======================================================================================================
// Silence, decay to exact zero, reset

void testSilenceAndDecay()
{
    const LiftTuning tuning;

    // Silence in, exact silence out, with the lift fully up.
    for (const Rate& rate : kRates)
        for (int numCh : { 1, 2 })
        {
            const Audio in = constant (toSamples (0.2, rate.fs), numCh, 0.0f);
            Lift lift = makeLift (rate.fs, numCh, tuning, true, 10.0f);
            CHECK_MSG (sameBits (runRandom (lift, in, kMaxBlock, 1100), in), "fs %g, %d ch: silence in does not give silence out", rate.fs, numCh);
            CHECK (std::isfinite (lift.lastBoostDb()));
        }

    // Loud noise, then digital silence: the output is exactly zero as soon as the delay has emptied.
    for (double fs : { 48000.0, 192000.0 })
    {
        const int la = toSamples (tuning.lookaheadSec, fs);
        const int loud = toSamples (0.2, fs);
        Audio in = constant (loud + toSamples (0.5, fs), 2, 0.0f);
        const auto noise = testutil::noise (2 * loud, 1101);
        for (int i = 0; i < loud; ++i)
        {
            in[0][i] = noise[static_cast<size_t> (i)];
            in[1][i] = noise[static_cast<size_t> (loud + i)];
        }
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio out = runRandom (lift, in, kMaxBlock, 1102);
        CHECK (allFinite (out));
        CHECK (out[0][loud + la - 1] != 0.0f);
        bool silent = true;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = loud + la; i < numSamples (in); ++i)
                silent = silent && out[ch][i] == 0.0f;
        CHECK_MSG (silent, "fs %g: output after the input has gone silent", fs);
    }

    // Sustained material at the ceiling: the boost is not just small, it reaches exactly zero and the
    // signal passes untouched. One attack time constant is 2 ms, so 1e-30 of the lift is 138 ms away:
    // still there after 100 ms, gone after 200 ms.
    for (double fs : { 44100.0, 192000.0 })
    {
        const int la = toSamples (tuning.lookaheadSec, fs);
        const int early = toSamples (0.1, fs), late = toSamples (0.2, fs);
        Audio in = constant (toSamples (0.4, fs), 2, 0.0f);
        for (int i = 0; i < numSamples (in); ++i)
        {
            in[0][i] = (i & 1) != 0 ? -1.0f : 1.0f;
            in[1][i] = 0.3f;
        }
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        Audio out = in;
        processInPlace (lift, out, 0, early);
        processInPlace (lift, out, early, 1);
        const float boostEarly = lift.lastBoostDb();
        processInPlace (lift, out, early + 1, late - early - 1);
        processInPlace (lift, out, late, numSamples (in) - late);
        CHECK_MSG (boostEarly > 0.0f && boostEarly < 1.0e-15f, "fs %g: boost %g dB after 100 ms", fs, static_cast<double> (boostEarly));
        CHECK_MSG (lift.lastBoostDb() == 0.0f, "fs %g: boost %g dB is left after 200 ms at the ceiling", fs, static_cast<double> (lift.lastBoostDb()));
        CHECK_MSG (sameBits (out, delayed (in, la), late), "fs %g: loud material is not passed untouched", fs);
    }

    // After a long silence nothing of the past is left: the response to new material is that of a
    // freshly prepared instance. (Not to the bit: the dynamics approach their rest state asymptotically.)
    {
        const double fs = 48000.0;
        const Audio probe = programme (toSamples (0.3, fs), 2, fs, 1103);
        const int loud = toSamples (0.5, fs), gap = toSamples (4.0, fs);
        Audio in = constant (loud + gap + numSamples (probe), 2, 0.0f);
        for (int ch = 0; ch < 2; ++ch)
        {
            for (int i = 0; i < loud; ++i)
                in[ch][i] = (i & 1) != 0 ? -1.0f : 1.0f;
            std::copy (probe[ch].begin(), probe[ch].end(), in[ch].begin() + loud + gap);
        }
        Lift used = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio out = run (used, in);
        Lift fresh = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio freshOut = run (fresh, probe);

        Audio tail = probe;
        for (int ch = 0; ch < 2; ++ch)
            std::copy (out[ch].begin() + loud + gap, out[ch].end(), tail[ch].begin());
        const double error = maxRelativeError (tail, freshOut);
        CHECK_MSG (error <= 1e-6, "the past is still audible after 4 s of silence (%.3g)", error);
    }
}

void testReset()
{
    const LiftTuning tuning;

    for (double fs : { 44100.0, 96000.0 })
        for (int numCh : { 1, 2 })
        {
            const Audio in = programme (toSamples (0.3, fs), numCh, fs, 1200);
            const Audio other = programme (toSamples (0.3, fs), numCh, fs, 1201);

            Lift lift = makeLift (fs, numCh, tuning, true, 9.0f);
            const Audio first = run (lift, in);

            // reset() forgets the audio, the detector and the dynamics; the settings stay.
            run (lift, other);
            lift.reset();
            CHECK_MSG (sameBits (run (lift, in), first), "fs %g, %d ch: reset() leaves state behind", fs, numCh);

            // So does a second prepare(), also at another rate in between.
            run (lift, other);
            lift.prepare (fs == 44100.0 ? 192000.0 : 44100.0, numCh, kMaxBlock, tuning);
            run (lift, other);
            lift.prepare (fs, numCh, kMaxBlock, tuning);
            CHECK_MSG (sameBits (run (lift, in), first), "fs %g, %d ch: prepare() leaves state behind", fs, numCh);
            CHECK (lift.latency() == toSamples (tuning.lookaheadSec, fs));
        }

    // An empty block does nothing, and reports no boost.
    {
        Lift lift = makeLift (48000.0, 2, tuning, true, 10.0f);
        const Audio in = constant (2000, 2, kBed);
        Audio out = in;
        processInPlace (lift, out, 0, 0);
        CHECK (lift.lastBoostDb() == 0.0f);
        processInPlace (lift, out, 0, 1000);
        CHECK_NEAR (lift.lastBoostDb(), 10.0, 1e-4);
        processInPlace (lift, out, 1000, 0);
        CHECK (lift.lastBoostDb() == 0.0f);
        processInPlace (lift, out, 1000, 1000);

        Lift straight = makeLift (48000.0, 2, tuning, true, 10.0f);
        CHECK (sameBits (out, run (straight, in)));
    }

    // Before prepare() there is nothing to process with: the buffer is left alone.
    {
        Lift lift;
        CHECK (lift.latency() == 0);
        const Audio in = programme (256, 2, 48000.0, 1202);
        CHECK (sameBits (run (lift, in), in));
    }
}

//======================================================================================================
// Extreme input

void testExtremeInput()
{
    const LiftTuning tuning;
    const double fs = 48000.0;
    const int la = 240;
    const double maxGain = std::pow (10.0, 10.0 / 20.0);

    // Programme with passages a million times over the ceiling.
    {
        Audio in = programme (toSamples (1.0, fs), 2, fs, 1300);
        const auto huge = testutil::noise (toSamples (0.3, fs), 1301, 1.0e6f);
        for (int ch = 0; ch < 2; ++ch)
        {
            std::copy (huge.begin(), huge.end(), in[ch].begin());
            std::copy (huge.begin(), huge.begin() + toSamples (0.05, fs), in[ch].begin() + toSamples (0.6, fs));
            in[ch][static_cast<size_t> (toSamples (0.9, fs))] = ch == 0 ? 1.0e6f : -1.0e6f;
        }
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio out = runRandom (lift, in, kMaxBlock, 1302);
        CHECK (allFinite (out));

        bool bounded = true;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = la; i < numSamples (in); ++i)
            {
                const double x = std::abs (static_cast<double> (in[ch][i - la])), y = std::abs (static_cast<double> (out[ch][i]));
                bounded = bounded && y >= x && y <= x * maxGain * (1.0 + 2e-7);
            }
        CHECK_MSG (bounded, "the gain leaves 1 .. 10 dB on extreme input");
        CHECK (maxRelativeError (out, reference (in, fs, 10.0, tuning).out) <= kReferenceTolerance);

        // Well inside the first huge passage nothing is added at all.
        Audio expected = delayed (in, la);
        bool untouched = true;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = toSamples (0.2, fs); i < toSamples (0.3, fs); ++i)
                untouched = untouched && out[ch][i] == expected[ch][i];
        CHECK (untouched);
    }

    // Tiny values: a bed just above the denormal range gets the plain lift, denormals stay finite.
    {
        const Audio in { std::vector<float> (static_cast<size_t> (toSamples (0.1, fs)), 1.0e-30f),
                         std::vector<float> (static_cast<size_t> (toSamples (0.1, fs)), -1.0e-42f) };
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio out = runRandom (lift, in, kMaxBlock, 1303);
        CHECK (allFinite (out));
        CHECK_NEAR (appliedDb (in, out, 0, numSamples (in) - 1, la), 10.0, 1e-4);
        CHECK (out[1][static_cast<size_t> (numSamples (in) - 1)] <= in[1][0]);      // boosted, still negative
    }

    // A sample that is not a number, or infinite, comes out where it went in and poisons nothing:
    // every other output sample is finite and the lift carries on.
    {
        const int nanAt = toSamples (0.1, fs), infAt = toSamples (0.2, fs);
        Audio in = constant (toSamples (1.2, fs), 2, kBed);
        in[0][nanAt] = std::numeric_limits<float>::quiet_NaN();
        in[1][infAt] = -std::numeric_limits<float>::infinity();
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        const Audio out = runRandom (lift, in, kMaxBlock, 1304);

        bool clean = true;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < numSamples (in); ++i)
                if (! ((ch == 0 && i == nanAt + la) || (ch == 1 && i == infAt + la)))
                    clean = clean && std::isfinite (out[ch][i]);
        CHECK (clean);
        CHECK (std::isnan (out[0][nanAt + la]));
        CHECK (std::isinf (out[1][infAt + la]) && out[1][infAt + la] < 0.0f);

        // The NaN has no level: the bed around it keeps its lift. The infinity is as loud as it gets:
        // the lift is pulled back for it and has returned a second later.
        CHECK_NEAR (appliedDb (in, out, 1, nanAt + la, la), 10.0, 1e-3);
        CHECK (appliedDb (in, out, 0, infAt + la, la) < 1.0);
        CHECK_NEAR (appliedDb (in, out, 0, numSamples (in) - 1, la), 10.0, 1e-3);
    }
}

//======================================================================================================
// Switching and amount changes, on a quiet bed where the dynamics rest and the boost is the effective amount

void testSwitchFade()
{
    struct Case { double fs; float fadeSec; int fade; };
    const Case cases[] = {
        { 48000.0, 0.02f, 960 }, { 44100.0, 0.02f, 882 }, { 192000.0, 0.02f, 3840 },    // the default, by hand
        { 48000.0, 0.005f, 240 },                                                         // the tuning field is live
        { 48000.0, 0.0f, 1 },                                                             // no fade: a switch on the next sample
    };

    for (const Case& c : cases)
    {
        LiftTuning tuning;
        tuning.switchFadeSec = c.fadeSec;
        const float amount = 8.0f;
        const int la = toSamples (tuning.lookaheadSec, c.fs);
        const int n = c.fade, segment = n + toSamples (0.05, c.fs);
        const Audio in = constant (3 * segment, 2, kBed);
        const Audio pure = delayed (in, la);

        // Starts switched off: a delay.
        Lift lift = makeLift (c.fs, 2, tuning, false, amount);
        Audio out = in;
        processInPlace (lift, out, 0, segment);
        CHECK (lift.lastBoostDb() == 0.0f);

        // On: the k-th sample after the switch has k/n of the amount, then all of it.
        lift.setParams (true, amount);
        testutil::forRandomBlocks (segment, kMaxBlock, 1400, [&] (int offset, int count) { processInPlace (lift, out, segment + offset, count); });
        double worst = 0.0;
        for (int k = 1; k <= segment; ++k)
            worst = std::max (worst, std::abs (appliedDb (in, out, 0, segment + k - 1, la) - static_cast<double> (amount) * std::min (k, n) / n));
        CHECK_MSG (worst <= 2e-5, "fs %g, fade %d: fade-in off the straight line by %.3g dB", c.fs, n, worst);

        // Off: the mirror image, and from the n-th sample on the output is the delayed input to the bit.
        lift.setParams (false, amount);
        testutil::forRandomBlocks (n, kMaxBlock, 1401, [&] (int offset, int count) { processInPlace (lift, out, 2 * segment + offset, count); });
        processInPlace (lift, out, 2 * segment + n, segment - n);
        CHECK_MSG (lift.lastBoostDb() == 0.0f, "fs %g, fade %d: boost left after the fade-out", c.fs, n);
        worst = 0.0;
        for (int k = 1; k <= segment; ++k)
            worst = std::max (worst, std::abs (appliedDb (in, out, 0, 2 * segment + k - 1, la) - static_cast<double> (amount) * std::max (n - k, 0) / n));
        CHECK_MSG (worst <= 2e-5, "fs %g, fade %d: fade-out off the straight line by %.3g dB", c.fs, n, worst);
        CHECK_MSG (sameBits (out, pure, 2 * segment + n - 1), "fs %g, fade %d: not a pure delay once faded out", c.fs, n);
        CHECK (sameBits (Audio { out[0] }, Audio { out[1] }));

        // The part before the switch was a pure delay too.
        Audio head = out, pureHead = pure;
        for (int ch = 0; ch < 2; ++ch) { head[ch].resize (static_cast<size_t> (segment)); pureHead[ch].resize (static_cast<size_t> (segment)); }
        CHECK (sameBits (head, pureHead));
    }

    // Switching off in the middle of programme: the boost shrinks to nothing without a step, and the
    // sample after the fade is the delayed input. Read from a probe channel.
    {
        const double fs = 48000.0;
        const LiftTuning tuning;
        const int la = 240, n = 960, at = toSamples (0.25, fs);
        const float probe = 1.0e-4f;
        Audio in = programme (toSamples (0.5, fs), 2, fs, 1402);
        std::fill (in[1].begin(), in[1].end(), probe);

        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        Audio out = in;
        processInPlace (lift, out, 0, at);
        lift.setParams (false, 10.0f);
        processInPlace (lift, out, at, numSamples (in) - at);

        // During the fade the boost is at most what is left of the amount.
        bool inside = true;
        for (int k = 1; k <= n; ++k)
        {
            const double boost = 20.0 * std::log10 (static_cast<double> (out[1][at + k - 1]) / static_cast<double> (probe));
            inside = inside && boost >= -1e-6 && boost <= 10.0 * (n - k) / n + 1e-5;
        }
        CHECK (inside);
        CHECK (sameBits (out, delayed (in, la), at + n - 1));
    }
}

void testAmountSmoothing()
{
    struct Case { double fs; float smoothSec; };
    const Case cases[] = { { 48000.0, 0.03f }, { 88200.0, 0.03f }, { 48000.0, 0.008f }, { 48000.0, 0.0f } };

    for (const Case& c : cases)
    {
        LiftTuning tuning;
        tuning.gainSmoothSec = c.smoothSec;
        const int la = toSamples (tuning.lookaheadSec, c.fs);
        const int segment = toSamples (0.5, c.fs);
        const Audio in = constant (3 * segment, 1, kBed);
        const double keep = c.smoothSec > 0.0f ? std::exp (-1.0 / (static_cast<double> (c.smoothSec) * c.fs)) : 0.0;   // what one sample leaves of the distance

        // The first block after prepare() starts at the settings: no fade-in, no ramp from zero.
        Lift lift = makeLift (c.fs, 1, tuning, true, 8.0f);
        Audio out = in;
        processInPlace (lift, out, 0, 1);
        CHECK_NEAR (lift.lastBoostDb(), 8.0, 1e-5);
        processInPlace (lift, out, 1, segment - 1);
        CHECK_NEAR (appliedDb (in, out, 0, la, la), 8.0, 2e-5);

        // 8 dB -> 3 dB: the k-th sample after the change has 3 + 5 keep^k.
        lift.setParams (true, 3.0f);
        testutil::forRandomBlocks (segment, kMaxBlock, 1500, [&] (int offset, int count) { processInPlace (lift, out, segment + offset, count); });
        double worst = 0.0;
        for (int k = 1; k <= segment; ++k)
            worst = std::max (worst, std::abs (appliedDb (in, out, 0, segment + k - 1, la) - (3.0 + 5.0 * std::pow (keep, k))));
        CHECK_MSG (worst <= 2e-5, "fs %g, smoothing %g s: amount step off the exponential by %.3g dB", c.fs, static_cast<double> (c.smoothSec), worst);

        // 3 dB -> 25 dB: limited to 10 dB, approached from below and never exceeded.
        lift.setParams (true, 25.0f);
        processInPlace (lift, out, 2 * segment, segment);
        worst = 0.0;
        double highest = 0.0;
        const double start = 3.0 + 5.0 * std::pow (keep, segment);
        for (int k = 1; k <= segment; ++k)
        {
            const double boost = appliedDb (in, out, 0, 2 * segment + k - 1, la);
            worst = std::max (worst, std::abs (boost - (10.0 + (start - 10.0) * std::pow (keep, k))));
            highest = std::max (highest, boost);
        }
        CHECK_MSG (worst <= 2e-5, "fs %g: amount step up off the exponential by %.3g dB", c.fs, worst);
        CHECK_MSG (highest <= 10.0 + 2e-6, "fs %g: boost reaches %.7f dB", c.fs, highest);
        CHECK (lift.lastBoostDb() <= 10.0f);
    }

    // Amount turned down to 0 while switched on: the boost decays to exactly nothing and the stage
    // becomes a pure delay. 1e-30 of 10 dB is 71.4 time constants of 30 ms = 2.14 s away.
    {
        const double fs = 48000.0;
        const LiftTuning tuning;
        const int la = 240, lead = toSamples (0.1, fs);
        const Audio in = constant (lead + toSamples (2.6, fs), 2, kBed);
        Lift lift = makeLift (fs, 2, tuning, true, 10.0f);
        Audio out = in;
        processInPlace (lift, out, 0, lead);
        lift.setParams (true, 0.0f);

        const int soon = toSamples (1.9, fs), late = toSamples (2.4, fs);
        int pos = lead;
        while (pos < lead + soon)
        {
            const int count = std::min (kMaxBlock, lead + soon - pos);
            processInPlace (lift, out, pos, count);
            pos += count;
        }
        CHECK_MSG (lift.lastBoostDb() > 0.0f && lift.lastBoostDb() < 1.0e-20f, "boost %g dB after 1.9 s", static_cast<double> (lift.lastBoostDb()));
        while (pos < lead + late)
        {
            const int count = std::min (kMaxBlock, lead + late - pos);
            processInPlace (lift, out, pos, count);
            pos += count;
        }
        processInPlace (lift, out, pos, numSamples (in) - pos);
        CHECK_MSG (lift.lastBoostDb() == 0.0f, "boost %g dB is left 2.4 s after the amount went to 0", static_cast<double> (lift.lastBoostDb()));
        CHECK (sameBits (out, delayed (in, la), lead + late));

        // And it comes back when asked.
        lift.setParams (true, 6.0f);
        Audio more = constant (toSamples (1.0, fs), 2, kBed);
        const Audio moreIn = more;
        processInPlace (lift, more, 0, numSamples (more));
        CHECK_NEAR (20.0 * std::log10 (static_cast<double> (more[0][static_cast<size_t> (numSamples (more) - 1)]) / static_cast<double> (kBed)), 6.0, 1e-4);
    }

    // The amount keeps following its setting while the stage is off, so switching on fades in to the
    // amount that is set now, in one straight line.
    {
        const double fs = 48000.0;
        const LiftTuning tuning;
        const int la = 240, n = 960, segment = toSamples (0.5, fs);
        const Audio in = constant (2 * segment, 1, kBed);
        Lift lift = makeLift (fs, 1, tuning, false, 2.0f);
        Audio out = in;
        processInPlace (lift, out, 0, 10);
        lift.setParams (false, 9.0f);
        processInPlace (lift, out, 10, segment - 10);
        lift.setParams (true, 9.0f);
        processInPlace (lift, out, segment, segment);
        double worst = 0.0;
        for (int k = 1; k <= segment; ++k)
            worst = std::max (worst, std::abs (appliedDb (in, out, 0, segment + k - 1, la) - 9.0 * std::min (k, n) / n));
        CHECK_MSG (worst <= 1e-4, "fade-in after an amount change while off: off the straight line by %.3g dB", worst);
    }
}

//======================================================================================================

void reportSpeed()
{
    const double fs = 48000.0;
    const Audio in = programme (toSamples (10.0, fs), 2, fs, 1600);
    Lift lift = makeLift (fs, 2, LiftTuning {}, true, 10.0f);
    Audio out = in;
    const auto begin = std::chrono::steady_clock::now();
    for (int pos = 0; pos < numSamples (in); pos += kMaxBlock)
        processInPlace (lift, out, pos, std::min (kMaxBlock, numSamples (in) - pos));
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - begin).count();
    std::printf ("info: Lift, stereo programme at 48 kHz: %.1f ns per sample frame (%.0fx real time)\n",
                 1e9 * seconds / numSamples (in), 10.0 / seconds);
    CHECK (allFinite (out));
}

} // namespace

int main()
{
    testStaticCurve();
    testSteadyLevels();
    testLatency();
    testOffIsExactDelay();
    testAgainstReference();
    testTuningFields();
    testBounds();
    testLookahead();
    testProgrammeDependentRelease();
    testChannels();
    testBlockSizeInvariance();
    testQuickRelease();
    testCut();
    testNoAllocation();
    testSilenceAndDecay();
    testReset();
    testExtremeInput();
    testSwitchFade();
    testAmountSmoothing();
    reportSpeed();
    return testutil::finish ("test_lift");
}
