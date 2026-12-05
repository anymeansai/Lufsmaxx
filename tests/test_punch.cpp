// Tests for Punch, the transient lift that runs after the limiter and only acts near the ceiling.
//
// The applied boost is read from the audio. Where a test needs the gain at every sample, the second
// channel carries a probe: the constant 2^-20 (-120 dB), far too small to move the detector. It
// leaves the stage as probe * gain, and because the probe is a power of two, out / probe is the
// gain exactly.
//
// Expected boost curves come from a reference written straight from the specification in double
// precision: log-ratio detector, brute-force level gate and hold, direct Hann-weighted sum. The module's output is
// compared with itself only where that is the property under test (block sizes, reset, channels).

#include "TestUtil.h"

#include "lufsmaxx/Punch.h"

#include <algorithm>
#include <cstring>
#include <limits>

using namespace lufsmaxx;
using testutil::AllocGuard;

namespace {

constexpr double kPiRef = 3.14159265358979323846;
constexpr int kMaxBlock = 512;
constexpr float kProbe = 1.0f / 1048576.0f;     // 2^-20

/** Rates under test with round (0.002 * fs), the default look-ahead, worked out by hand. */
struct Rate { double fs; int lookahead; };
constexpr Rate kRates[] = { { 44100.0, 88 }, { 96000.0, 192 } };

//======================================================================================================
// Audio buffers and ways of running the module

using Audio = std::vector<std::vector<float>>;      // [channel][sample]

int frames (const Audio& a) { return a.empty() ? 0 : static_cast<int> (a.front().size()); }
int toSamples (double seconds, double fs) { return static_cast<int> (std::lround (seconds * fs)); }

Punch makePunch (double fs, int numCh, bool on, float amount, const PunchTuning& tuning = {})
{
    Punch p;
    p.prepare (fs, numCh, kMaxBlock, tuning);
    p.setParams (on, amount);
    return p;
}

void processAt (Punch& p, Audio& a, int offset, int n)
{
    float* ptrs[kMaxChannels] = { nullptr, nullptr };
    for (size_t ch = 0; ch < a.size(); ++ch)
        ptrs[ch] = a[ch].data() + offset;
    p.process (ptrs, n);
}

/** Blocks of kMaxBlock, the usual host pattern. */
Audio run (Punch& p, const Audio& in)
{
    Audio out = in;
    for (int pos = 0; pos < frames (in); pos += kMaxBlock)
        processAt (p, out, pos, std::min (kMaxBlock, frames (in) - pos));
    return out;
}

/** The input `delay` samples late, zeros first: what a pure delay must produce. */
Audio delayed (const Audio& in, int delay)
{
    Audio out = in;
    for (size_t ch = 0; ch < in.size(); ++ch)
        for (int i = 0; i < frames (in); ++i)
            out[ch][i] = i >= delay ? in[ch][i - delay] : 0.0f;
    return out;
}

/** Bit for bit, from sample `from` on. Tells +0 from -0. */
bool sameBits (const Audio& a, const Audio& b, int from = 0)
{
    if (a.size() != b.size() || frames (a) != frames (b))
        return false;
    const int n = frames (a) - from;
    for (size_t ch = 0; ch < a.size(); ++ch)
        if (n > 0 && std::memcmp (a[ch].data() + from, b[ch].data() + from, static_cast<size_t> (n) * sizeof (float)) != 0)
            return false;
    return true;
}

/** Boost in dB on output sample i, read from the probe channel. */
double probeDb (const Audio& out, int i) { return 20.0 * std::log10 (static_cast<double> (out[1][i]) / kProbe); }

//======================================================================================================
// Signals

/** Drum-like programme, as the limiter leaves it: a quiet sine bed with a decaying noise hit every
    120 ms that starts at the ceiling, where the gate is open. */
std::vector<float> hits (int n, double fs, uint32_t seed)
{
    auto x = testutil::sine (n, 220.0, fs, 0.03f);
    const auto burst = testutil::noise (n, seed, 1.0f);
    const int period = toSamples (0.12, fs);
    const double decay = 0.03 * fs;
    for (int i = 0; i < n; ++i)
        x[i] += burst[i] * static_cast<float> (std::exp (-static_cast<double> (i % period) / decay));
    return x;
}

/** Near silence (-80 dB noise) up to `onset`, then a sine of `amp` that starts at its peak. */
std::vector<float> onsetSignal (int n, int onset, double fs, float amp, uint32_t seed, double freq = 1000.0)
{
    auto x = testutil::noise (n, seed, 1.0e-4f);
    const auto tone = testutil::sine (n - onset, freq, fs, amp, 0.5 * kPiRef);
    std::copy (tone.begin(), tone.end(), x.begin() + onset);
    return x;
}

//======================================================================================================
// Reference: the specification, literally

struct Reference
{
    std::vector<double> boostDb;    ///< boost on each output sample
    int lastActive = -1;            ///< last input sample with a raw boost above 0
};

Reference reference (const Audio& in, double fs, const PunchTuning& t, double amount)
{
    const int n = frames (in);
    const int hold = toSamples (t.holdSec, fs);
    const int len = 2 * toSamples (t.lookaheadSec, fs) + 1;
    const auto gateOf = [&] (double peak)
    {
        return peak > 0.0 ? std::clamp ((20.0 * std::log10 (peak) - t.gateStartDb) / t.gateRangeDb, 0.0, 1.0) : 0.0;
    };
    const double fastCoeff = onePoleCoeff (t.fastSec, fs);
    const double slowCoeff = onePoleCoeff (t.slowSec, fs);

    Reference r;
    std::vector<double> level (static_cast<size_t> (n)), raw (static_cast<size_t> (n)), held (static_cast<size_t> (n));
    double fast = 0.0, slow = 0.0;

    for (int i = 0; i < n; ++i)
    {
        for (const auto& ch : in)
            level[i] = std::max (level[i], std::abs (static_cast<double> (ch[i])));
        fast += fastCoeff * (level[i] - fast);
        slow += slowCoeff * (level[i] - slow);
        if (fast < 1e-30) fast = 0.0;
        if (slow < 1e-30) slow = 0.0;
        const double d = 20.0 * std::log10 ((fast + 1e-9) / (slow + 1e-9));
        const double gate = gateOf (*std::max_element (level.begin() + std::max (0, i - len + 1), level.begin() + i + 1));
        raw[i] = amount * t.maxBoostDb * std::clamp ((d - t.sensitivityDb) / t.rangeDb, 0.0, 1.0) * gate;
        if (raw[i] > 0.0)
            r.lastActive = i;
    }

    for (int i = 0; i < n; ++i)
        held[i] = *std::max_element (raw.begin() + std::max (0, i - hold), raw.begin() + i + 1);

    std::vector<double> w (static_cast<size_t> (len));
    for (int m = 0; m < len; ++m)
        w[m] = (1.0 - std::cos (2.0 * kPiRef * (m + 0.5) / len)) / len;

    r.boostDb.assign (static_cast<size_t> (n), 0.0);
    for (int i = 0; i < n; ++i)
        for (int m = 0; m < len && m <= i; ++m)
            r.boostDb[i] += w[m] * held[i - m];
    return r;
}

//======================================================================================================
// Tests

/** An impulse leaves exactly latency() = 2 * LA samples later, with the stage off and on. */
void testLatency()
{
    for (const auto& rate : kRates)
    {
        const int expected = 2 * rate.lookahead;

        for (const bool on : { false, true })
        {
            auto p = makePunch (rate.fs, 2, on, 2.0f);
            CHECK (p.latency() == expected);

            Audio in (2, std::vector<float> (2000, 0.0f));
            in[0][100] = 0.5f;
            in[1][300] = -0.25f;
            const Audio out = run (p, in);

            for (int ch = 0; ch < 2; ++ch)
            {
                const int src = ch == 0 ? 100 : 300;
                int wrong = 0;
                for (int i = 0; i < frames (out); ++i)
                    if ((out[ch][i] != 0.0f) != (i == src + expected))
                        ++wrong;
                CHECK_MSG (wrong == 0, "fs %g on %d ch %d: %d samples out of place", rate.fs, on, ch, wrong);

                const float y = out[ch][src + expected], x = in[ch][src];
                if (on) CHECK (std::abs (y) >= std::abs (x) && (y > 0.0f) == (x > 0.0f));
                else    CHECK (y == x);
            }
        }
    }
}

/** Off, amount 0 (or out of range below), or no boost in the tuning: a bit-exact delay from the start. */
void testInactiveIsPureDelay()
{
    for (const auto& rate : kRates)
    {
        const int n = toSamples (1.0, rate.fs);
        const Audio in { hits (n, rate.fs, 1), hits (n, rate.fs, 2) };
        const Audio want = delayed (in, 2 * rate.lookahead);

        struct Case { bool on; float amount; float maxBoostDb; };
        const Case cases[] = { { false, 1.0f, 6.0f }, { false, 2.0f, 6.0f }, { true, 0.0f, 6.0f },
                               { true, -1.0f, 6.0f }, { true, std::numeric_limits<float>::quiet_NaN(), 6.0f },
                               { true, 2.0f, 0.0f } };

        for (const auto& c : cases)
        {
            PunchTuning t;
            t.maxBoostDb = c.maxBoostDb;
            auto p = makePunch (rate.fs, 2, c.on, c.amount, t);
            CHECK_MSG (sameBits (run (p, in), want), "fs %g on %d amount %g maxBoost %g", rate.fs, c.on,
                       static_cast<double> (c.amount), static_cast<double> (c.maxBoostDb));
        }
    }
}

/** Once the detector has settled on a steady sine, the output is the delayed input, bit for bit. */
void testSteadySineIsDelayedCopy()
{
    for (const auto& rate : kRates)
        for (const int numCh : { 1, 2 })
        {
            const int n = toSamples (1.0, rate.fs);
            Audio in { testutil::sine (n, 1000.0, rate.fs, 0.9f) };     // near the ceiling: the gate is open
            if (numCh == 2)
                in.push_back (testutil::sine (n, 1000.0, rate.fs, 0.3f, 1.0));

            auto p = makePunch (rate.fs, numCh, true, 2.0f);
            const Audio out = run (p, in);
            const Audio want = delayed (in, 2 * rate.lookahead);

            CHECK_MSG (! sameBits (out, want), "fs %g: the start of the sine should be boosted", rate.fs);
            CHECK_MSG (sameBits (out, want, toSamples (0.5, rate.fs)), "fs %g ch %d: settled sine not a pure delay",
                       rate.fs, numCh);
        }
}

/** An onset from near silence: the boost follows the specification, is (almost) amount * maxBoostDb
    times the gate on the attack, and is gone exactly hold + 2 * LA after the detector lets go. At the
    ceiling the gate is fully open; 3 dB under it, about half open. */
void testOnsetBoost()
{
    for (const auto& rate : kRates)
        for (const float amount : { 1.0f, 1.5f })
            for (const float amp : { 1.0f, 0.7f })
            {
                const double fs = rate.fs;
                const int n = toSamples (0.5, fs), onset = toSamples (0.2, fs);
                const int lat = 2 * rate.lookahead;
                const Audio in { onsetSignal (n, onset, fs, amp, 3), std::vector<float> (static_cast<size_t> (n), kProbe) };

                const PunchTuning t;
                auto p = makePunch (fs, 2, true, amount, t);
                const Audio out = run (p, in);
                const Reference ref = reference (in, fs, t, amount);
                const double gate = std::clamp ((testutil::toDb (amp) - t.gateStartDb) / t.gateRangeDb, 0.0, 1.0);
                const double full = amount * t.maxBoostDb * gate;
                CHECK (gate > 0.4);

                double worst = 0.0;
                for (int i = lat; i < n; ++i)
                    worst = std::max (worst, std::abs (probeDb (out, i) - ref.boostDb[i]));
                CHECK_MSG (worst < 1e-3, "fs %g amount %g amp %g: %.3g dB away from the specification", fs,
                           static_cast<double> (amount), static_cast<double> (amp), worst);

                // The attack sample itself leaves with the full (gated) boost.
                CHECK_NEAR (probeDb (out, onset + lat), full, 0.01);

                // Before the onset nothing gets a boost: the -80 dB noise floor is far under the gate,
                // its own start from silence included.
                bool quiet = true;
                for (int i = lat; i < onset; ++i)
                    quiet = quiet && out[1][i] == kProbe;
                CHECK_MSG (quiet, "fs %g: boost before the onset", fs);

                // The detector lets go within the release of the slow follower; hold and ramps later the
                // output is the delayed input again, bit for bit.
                const int end = ref.lastActive + toSamples (t.holdSec, fs) + lat;
                CHECK (ref.lastActive > onset && ref.lastActive < onset + toSamples (0.15, fs));
                CHECK (end + 1 < n);
                CHECK_MSG (sameBits (out, delayed (in, lat), end + 1), "fs %g amount %g: boost outlives hold + ramps",
                           fs, static_cast<double> (amount));
            }
}

/** The level gate: a click from silence gets amount * maxBoostDb times
    clamp ((level - gateStartDb) / gateRangeDb, 0, 1). A -20 dBFS click, far under the ceiling, is
    left exactly as it was (a pure delay); lowering gateStartDb opens the gate for it. */
void testGate()
{
    for (const auto& rate : kRates)
    {
        const double fs = rate.fs;
        const int n = toSamples (0.3, fs), at = toSamples (0.1, fs), lat = 2 * rate.lookahead;
        const float amount = 2.0f;

        PunchTuning lowered;
        lowered.gateStartDb = -30.0f;
        lowered.gateRangeDb = 12.0f;

        for (const PunchTuning& t : { PunchTuning {}, lowered })
            for (const double clickDb : { -20.0, -6.5, -3.0, -1.0, 0.0 })
            {
                const auto click = static_cast<float> (std::pow (10.0, clickDb / 20.0));
                Audio in (2, std::vector<float> (static_cast<size_t> (n), 0.0f));
                in[0][static_cast<size_t> (at)] = click;
                in[1][static_cast<size_t> (at)] = -0.5f * click;

                auto p = makePunch (fs, 2, true, amount, t);
                const Audio out = run (p, in);

                const double gate = std::clamp ((testutil::toDb (click) - t.gateStartDb) / t.gateRangeDb, 0.0, 1.0);
                const double expected = amount * t.maxBoostDb * gate;
                const double got = testutil::toDb (static_cast<double> (out[0][at + lat]) / click);
                CHECK_MSG (std::abs (got - expected) < 1e-3, "fs %g gate start %g, click %g dB: boost %.4f dB, expected %.4f",
                           fs, static_cast<double> (t.gateStartDb), clickDb, got, expected);

                if (gate == 0.0)
                    CHECK_MSG (sameBits (out, delayed (in, lat)), "fs %g gate start %g, click %g dB: not a pure delay",
                               fs, static_cast<double> (t.gateStartDb), clickDb);
            }

        // The case the gate is for, spelled out: a -20 dBFS click at Punch 200 %, default tuning.
        Audio in (2, std::vector<float> (static_cast<size_t> (n), 0.0f));
        in[0][static_cast<size_t> (at)] = 0.1f;
        in[1][static_cast<size_t> (at)] = 0.1f;
        auto p = makePunch (fs, 2, true, amount);
        CHECK_MSG (sameBits (run (p, in), delayed (in, lat)), "fs %g: the -20 dBFS click was changed", fs);
    }
}

/** 0 <= boost <= amount * maxBoostDb on busy material, and attacks get close to the maximum. */
void testBoostBounds()
{
    for (const auto& rate : kRates)
    {
        const int n = toSamples (1.5, rate.fs), lat = 2 * rate.lookahead;
        const Audio in { hits (n, rate.fs, 4), std::vector<float> (static_cast<size_t> (n), kProbe) };

        for (const float amount : { 0.5f, 1.0f, 2.0f })
        {
            auto p = makePunch (rate.fs, 2, true, amount);
            const Audio out = run (p, in);
            const double limit = amount * PunchTuning {}.maxBoostDb;

            float lowest = std::numeric_limits<float>::max();
            double highest = 0.0;
            for (int i = lat; i < n; ++i)
            {
                lowest = std::min (lowest, out[1][i]);
                highest = std::max (highest, probeDb (out, i));
            }
            CHECK (lowest >= kProbe);
            CHECK_MSG (highest <= limit + 1e-4, "fs %g amount %g: boost %.6f dB", rate.fs, static_cast<double> (amount), highest);
            CHECK_MSG (highest > 0.9 * limit, "fs %g amount %g: hits only reach %.3f dB", rate.fs, static_cast<double> (amount), highest);
        }
    }
}

/** One gain for all channels: an attack on one channel lifts the other by the same amount. */
void testLinkedChannels()
{
    for (const auto& rate : kRates)
    {
        const double fs = rate.fs;
        const int n = toSamples (0.5, fs), onset = toSamples (0.3, fs), lat = 2 * rate.lookahead;
        const Audio in { testutil::sine (n, 1000.0, fs, 0.25f), onsetSignal (n, onset, fs, 0.9f, 5, 1500.0) };

        auto p = makePunch (fs, 2, true, 1.0f);
        const Audio out = run (p, in);

        double mismatch = 0.0, steadyLift = 1.0;
        for (int i = lat; i < n; ++i)
        {
            const double x0 = in[0][i - lat], x1 = in[1][i - lat];
            if (std::abs (x0) < 1e-3 || std::abs (x1) < 1e-3)
                continue;
            const double g0 = out[0][i] / x0, g1 = out[1][i] / x1;
            mismatch = std::max (mismatch, std::abs (g0 - g1) / g0);
            if (i >= onset + lat && std::abs (x0) > 0.05)
                steadyLift = std::max (steadyLift, g0);
        }
        CHECK_MSG (mismatch <= 1e-6, "fs %g: channel gains differ by %.3g", fs, mismatch);
        CHECK_MSG (testutil::toDb (steadyLift) > 3.0, "fs %g: steady channel lifted only %.3f dB", fs, testutil::toDb (steadyLift));

        // Swapping the channels swaps the output, bit for bit.
        auto q = makePunch (fs, 2, true, 1.0f);
        const Audio swapped = run (q, Audio { in[1], in[0] });
        CHECK (sameBits (swapped, Audio { out[1], out[0] }));
    }
}

/** Any split into blocks, and one call far larger than maxBlockSize, give the same bits. */
void testBlockSizeInvariance()
{
    for (const auto& rate : kRates)
    {
        const int n = toSamples (2.0, rate.fs);
        const Audio in { hits (n, rate.fs, 6), hits (n, rate.fs, 7) };

        auto whole = makePunch (rate.fs, 2, true, 1.3f);
        Audio once = in;
        processAt (whole, once, 0, n);
        CHECK (! sameBits (once, delayed (in, 2 * rate.lookahead)));

        for (const uint32_t seed : { 1u, 2u, 3u })
        {
            auto p = makePunch (rate.fs, 2, true, 1.3f);
            Audio out = in;
            testutil::forRandomBlocks (n, kMaxBlock, seed, [&] (int offset, int len) { processAt (p, out, offset, len); });
            CHECK_MSG (sameBits (out, once), "fs %g seed %u", rate.fs, seed);
        }
    }
}

/** process(), setParams() and reset() never touch the heap. */
void testNoAllocation()
{
    for (const auto& rate : kRates)
    {
        const int n = toSamples (0.5, rate.fs);
        Audio buf { hits (n, rate.fs, 8), hits (n, rate.fs, 9) };
        auto p = makePunch (rate.fs, 2, true, 1.0f);

        long allocs = 0;
        testutil::forRandomBlocks (n, kMaxBlock, 4, [&] (int offset, int len)
        {
            AllocGuard guard;
            p.setParams (true, 0.5f + static_cast<float> (offset % 3));
            processAt (p, buf, offset, len);
            allocs += guard.count();
        });
        {
            AllocGuard guard;
            p.reset();
            allocs += guard.count();
        }
        CHECK (allocs == 0);
    }
}

/** Silence gives exact silence, the state returns to that of reset(), and huge, infinite or NaN
    samples do not spread beyond themselves. */
void testSilenceAndExtremes()
{
    for (const auto& rate : kRates)
        for (const int numCh : { 1, 2 })
        {
            const double fs = rate.fs;
            const int lat = 2 * rate.lookahead;
            const int shortLen = toSamples (0.5, fs);
            const Audio probe (static_cast<size_t> (numCh), hits (shortLen, fs, 10));

            // Silence in, silence out.
            {
                auto p = makePunch (fs, numCh, true, 2.0f);
                const Audio out = run (p, Audio (static_cast<size_t> (numCh), std::vector<float> (static_cast<size_t> (toSamples (1.0, fs)), 0.0f)));
                bool silent = true;
                for (const auto& ch : out)
                    for (float v : ch)
                        silent = silent && v == 0.0f && ! std::signbit (v);
                CHECK_MSG (silent, "fs %g ch %d", fs, numCh);
            }

            // Loud material, then 5 s of silence: the output ends in exact zeros and the stage then
            // behaves exactly like a fresh one.
            {
                auto used = makePunch (fs, numCh, true, 2.0f);
                Audio past (static_cast<size_t> (numCh), hits (toSamples (6.0, fs), fs, 11));
                for (auto& ch : past)
                    std::fill (ch.begin() + toSamples (1.0, fs), ch.end(), 0.0f);
                const Audio tail = run (used, past);
                bool zeros = true;
                for (const auto& ch : tail)
                    for (int i = toSamples (5.0, fs); i < frames (tail); ++i)
                        zeros = zeros && ch[i] == 0.0f;
                CHECK (zeros);

                auto fresh = makePunch (fs, numCh, true, 2.0f);
                CHECK_MSG (sameBits (run (used, probe), run (fresh, probe)), "fs %g ch %d: state did not decay to zero", fs, numCh);
            }

            // Huge samples: finite output. Inf and NaN come out where they went in and nowhere else.
            {
                auto p = makePunch (fs, numCh, true, 2.0f);
                Audio huge = probe;
                for (auto& ch : huge)
                    for (auto& v : ch)
                        v *= 1.0e30f;
                const Audio hugeOut = run (p, huge);
                bool finite = true;
                for (const auto& ch : hugeOut)
                    for (float v : ch)
                        finite = finite && std::isfinite (v);
                CHECK (finite);

                auto q = makePunch (fs, numCh, true, 2.0f);
                Audio bad = probe;
                bad[0][1000] = std::numeric_limits<float>::infinity();
                bad[static_cast<size_t> (numCh - 1)][3000] = std::numeric_limits<float>::quiet_NaN();
                const Audio badOut = run (q, bad);
                int spread = 0;
                for (int ch = 0; ch < numCh; ++ch)
                    for (int i = lat; i < frames (badOut); ++i)
                        if (std::isfinite (bad[ch][i - lat]) != std::isfinite (badOut[ch][i]))
                            ++spread;
                CHECK_MSG (spread == 0, "fs %g ch %d: %d samples wrongly (non-)finite", fs, numCh, spread);
            }
        }
}

} // namespace

namespace {

//======================================================================================================
// PunchDrive: the boost MultibandStage applies to its bands before limiting them.

PunchTuning driveTuning()
{
    PunchTuning t;
    t.driveMaxDb = 6.0f;
    t.driveHoldSec = 0.001f;
    t.driveRiseSec = 0.003f;
    t.driveReleaseSec = 0.012f;
    t.driveLookaheadSec = 0.005f;
    return t;
}

/** The drive straight from its specification, in double precision: brute-force hold, one-pole
    memory (with the module's float coefficients), direct Hann-weighted sum, output late by L. */
std::vector<double> driveReference (const std::vector<float>& level, double fs, const PunchTuning& t, double amount)
{
    const int n = static_cast<int> (level.size());
    const int hold = toSamples (t.driveHoldSec, fs) + 1;
    const int la = toSamples (t.driveLookaheadSec, fs);
    const int len = 2 * la + 1;
    const double rise = onePoleCoeff (t.driveRiseSec, fs);
    const double fall = onePoleCoeff (t.driveReleaseSec, fs);

    std::vector<double> overshoot (static_cast<size_t> (n)), raw (static_cast<size_t> (n)), out (static_cast<size_t> (n), 0.0);
    for (int i = 0; i < n; ++i)
        overshoot[static_cast<size_t> (i)] = level[static_cast<size_t> (i)] > 1.0f ? 20.0 * std::log10 (static_cast<double> (level[static_cast<size_t> (i)])) : 0.0;

    double memory = 0.0;
    for (int i = 0; i < n; ++i)
    {
        double held = 0.0;
        for (int k = std::max (0, i - hold + 1); k <= i; ++k)
            held = std::max (held, overshoot[static_cast<size_t> (k)]);
        memory += (held > memory ? rise : fall) * (held - memory);
        raw[static_cast<size_t> (i)] = amount * std::min (static_cast<double> (t.driveMaxDb), std::abs (held - memory));
    }

    for (int i = 0; i < n; ++i)
        for (int m = 0; m < len && m <= i; ++m)
            out[static_cast<size_t> (i)] += (1.0 - std::cos (2.0 * kPiRef * (m + 0.5) / len)) / len * raw[static_cast<size_t> (i - m)];
    return out;
}

/** Linked level of a loud passage, a quiet gap, a short peak and silence: every shape the drive meets. */
std::vector<float> driveLevels (double fs)
{
    std::vector<float> x;
    const auto add = [&] (double seconds, float v) { x.insert (x.end(), static_cast<size_t> (toSamples (seconds, fs)), v); };
    add (0.05, 0.5f);       // under the ceiling: nothing
    add (0.15, 2.0f);       // 6 dB over for long: an attack, then steady limiting
    add (0.12, 0.3f);       // the limiting stops: the boost fades
    add (0.002, 4.0f);      // a short peak
    add (0.1, 0.1f);
    return x;
}

/** Inactive without a maximum; with one, the output matches the specification, comes back to zero during
    steady limiting, rises before an attack (look-ahead) and fades after the limiting stops. */
void testDrive()
{
    for (const auto& rate : kRates)
    {
        PunchDrive off;
        off.prepare (rate.fs, PunchTuning {});
        off.setParams (true, 1.0f);
        std::vector<float> buf (300, 3.0f);
        off.process (buf.data(), buf.data(), 300);
        CHECK (! off.active() && off.lookahead() == 0);
        CHECK (std::all_of (buf.begin(), buf.end(), [] (float v) { return v == 0.0f; }));

        const PunchTuning t = driveTuning();
        const std::vector<float> level = driveLevels (rate.fs);
        const int n = static_cast<int> (level.size());
        const int la = toSamples (t.driveLookaheadSec, rate.fs);

        PunchDrive d;
        d.prepare (rate.fs, t);
        d.setParams (true, 1.3f);
        CHECK (d.active() && d.lookahead() == la);
        std::vector<float> out (level.size());
        d.process (level.data(), out.data(), n);

        const std::vector<double> ref = driveReference (level, rate.fs, t, 1.3);
        double worst = 0.0;
        for (int i = 0; i < n; ++i)
            worst = std::max (worst, std::abs (out[static_cast<size_t> (i)] - ref[static_cast<size_t> (i)]));
        CHECK_MSG (worst < 2.0e-4, "fs %g: drive differs from the reference by %.3g dB", rate.fs, worst);

        // out[i] is the boost for input sample i - la.
        const auto boostAt = [&] (double seconds) { return out[static_cast<size_t> (toSamples (seconds, rate.fs) + la)]; };
        CHECK (boostAt (0.05 - 0.9 * t.driveLookaheadSec) > 0.0f);        // rises before the attack
        CHECK (boostAt (0.05 - 1.1 * t.driveLookaheadSec) == 0.0f);       // but not earlier than L
        CHECK (boostAt (0.19) < 1.0e-3f);                                 // steady limiting: none
        const float after = boostAt (0.205);
        const float later = boostAt (0.205 + t.driveReleaseSec);
        CHECK_MSG (after > 3.0f && later < after && later > 0.25f * after, "fs %g: %.3f then %.3f dB", rate.fs, after, later);
        CHECK (*std::max_element (out.begin(), out.end()) <= 1.3f * t.driveMaxDb + 1.0e-4f);
        CHECK (*std::min_element (out.begin(), out.end()) >= 0.0f);

        // Random blocks give the same bits across amount and switch changes, without allocating.
        const auto chopped = [&] (uint32_t seed, long* allocs)
        {
            PunchDrive p;
            p.prepare (rate.fs, t);
            std::vector<float> o = level;
            const int cuts[] = { 0, n / 3, n / 2, n };
            for (int part = 0; part < 3; ++part)
            {
                p.setParams (part < 2, part == 0 ? 2.0f : 0.7f);
                testutil::forRandomBlocks (cuts[part + 1] - cuts[part], kMaxBlock, seed + static_cast<uint32_t> (part),
                                           [&] (int offset, int len)
                {
                    AllocGuard guard;
                    float* const io = o.data() + cuts[part] + offset;
                    p.process (io, io, len);
                    if (allocs != nullptr) *allocs += guard.count();
                });
            }
            return o;
        };
        long allocs = 0;
        const std::vector<float> a = chopped (0, &allocs);
        CHECK (allocs == 0);
        CHECK (a == chopped (9, nullptr) && a == chopped (10, nullptr));
    }
}

/** Off or amount 0 gives zeros; extreme levels stay bounded; silence brings the state back to reset(). */
void testDriveExtremes()
{
    const double fs = 48000.0;
    const PunchTuning t = driveTuning();
    std::vector<float> level = driveLevels (fs);
    const int n = static_cast<int> (level.size());

    for (const float amount : { 0.0f, 1.0f })
    {
        PunchDrive d;
        d.prepare (fs, t);
        d.setParams (amount > 0.0f ? false : true, amount);
        std::vector<float> out (level.size(), 1.0f);
        d.process (level.data(), out.data(), n);
        CHECK (std::all_of (out.begin(), out.end(), [] (float v) { return v == 0.0f; }));
    }

    std::vector<float> wild = level;
    wild[1000] = std::numeric_limits<float>::infinity();
    wild[2000] = std::numeric_limits<float>::quiet_NaN();
    wild[3000] = 1.0e30f;
    wild.insert (wild.end(), static_cast<size_t> (toSamples (2.0, fs)), 0.0f);     // a long silence

    PunchDrive d;
    d.prepare (fs, t);
    d.setParams (true, 2.0f);
    std::vector<float> out (wild.size());
    d.process (wild.data(), out.data(), static_cast<int> (wild.size()));
    bool bounded = true;
    for (float v : out) bounded = bounded && v >= 0.0f && v <= 2.0f * t.driveMaxDb;
    CHECK (bounded);
    CHECK (out.back() == 0.0f);

    // After the silence the drive answers exactly as a fresh one.
    std::vector<float> again (level.size()), fresh (level.size());
    d.process (level.data(), again.data(), n);
    PunchDrive f;
    f.prepare (fs, t);
    f.setParams (true, 2.0f);
    f.process (level.data(), fresh.data(), n);
    CHECK (again == fresh);
}

} // namespace

int main()
{
    testLatency();
    testInactiveIsPureDelay();
    testSteadySineIsDelayedCopy();
    testOnsetBoost();
    testGate();
    testBoostBounds();
    testLinkedChannels();
    testBlockSizeInvariance();
    testNoAllocation();
    testSilenceAndExtremes();
    testDrive();
    testDriveExtremes();
    return testutil::finish ("test_punch");
}
