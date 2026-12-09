// Tests for SoftClip, the 4x oversampled soft clipper.
//
// Expectations come from the specification written out here in double precision (the curve), from
// the input itself (delays), or from hand-worked numbers. The module is only compared with itself
// where that is the property under test: block sizes, channels, and a switched run against one that
// was on (or off) all along.

#include "TestUtil.h"

#include "lufsmaxx/SoftClip.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

using namespace lufsmaxx;
using testutil::AllocGuard;

namespace {

constexpr int kMaxBlock = 512;
constexpr int kLatency = 37;        // default half-bands of 63 and 23 taps: 31 + (11 + 1) / 2, by hand
constexpr double kFloatStep = 1.2e-7;   // spacing of floats just below 1.0, rounded up
constexpr double kRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };

using Audio = std::vector<std::vector<float>>;     // [channel][sample]

struct Event { int pos; bool on; float mix; int shape; };

/** Runs `in` through a freshly prepared SoftClip. The settings change at the event positions (the
    first one at 0). Between events the audio goes through in one call (seed 0, which can be longer
    than maxBlock) or cut into random blocks. */
Audio run (double fs, const Audio& in, const std::vector<Event>& events, uint32_t seed = 0,
           int maxBlock = kMaxBlock, const SoftClipTuning& tuning = {})
{
    SoftClip clip;
    clip.prepare (fs, static_cast<int> (in.size()), maxBlock, tuning);
    Audio out = in;
    const int total = static_cast<int> (in[0].size());

    for (size_t e = 0; e < events.size(); ++e)
    {
        const Event& ev = events[e];
        const int end = e + 1 < events.size() ? events[e + 1].pos : total;
        clip.setParams (ev.on, ev.mix, ev.shape);

        const auto block = [&] (int offset, int n)
        {
            float* ptrs[kMaxChannels] = { nullptr, nullptr };
            for (size_t ch = 0; ch < out.size(); ++ch)
                ptrs[ch] = out[ch].data() + ev.pos + offset;
            clip.process (ptrs, n);
        };

        if (seed == 0)
            block (0, end - ev.pos);
        else
            testutil::forRandomBlocks (end - ev.pos, maxBlock, seed + static_cast<uint32_t> (e), block);
    }

    return out;
}

/** in[i - delay], with silence before the start. */
float delayed (const std::vector<float>& in, int i, int delay) { return i >= delay ? in[static_cast<size_t> (i - delay)] : 0.0f; }

/** The curve as the specification states it, in double precision. */
double refShape (double x, int s, const SoftClipTuning& t)
{
    const double v = std::abs (x) * static_cast<double> (t.drive[s]);
    const double v0 = static_cast<double> (t.kneeStart[s]);
    const double k = 1.0 - v0;
    double f = v;

    if (v >= v0 + 2.0 * k)
    {
        f = 1.0;
    }
    else if (v > v0)
    {
        const double u = (v - v0) / k;
        double p = 0.0, power = 1.0;
        for (float c : t.kneePoly) { power *= u; p += static_cast<double> (c) * power; }
        f = v0 + k * p;
    }

    return std::copysign (std::min (f, 1.0), x);
}

//======================================================================================================

void testShapeCurve()
{
    // Default knee, and a quartic that meets the same four end conditions (p(0)=0, p'(0)=1, p(2)=1,
    // p'(2)=0) with other drives and knee starts: every tuning field of the curve is live.
    SoftClipTuning quartic;
    quartic.drive[0] = 1.1f;  quartic.drive[1] = 1.7f;  quartic.drive[2] = 3.0f;
    quartic.kneeStart[0] = 0.9f;  quartic.kneeStart[1] = 0.3f;  quartic.kneeStart[2] = 0.6f;
    quartic.kneePoly[1] = -0.125f;  quartic.kneePoly[2] = -0.125f;  quartic.kneePoly[3] = 0.03125f;

    for (const SoftClipTuning& t : { SoftClipTuning(), quartic })
    {
        for (int s = 0; s < 3; ++s)
        {
            const float drive = t.drive[s], v0 = t.kneeStart[s];
            const float flatFrom = v0 + 2.0f * (1.0f - v0);
            const int steps = 40000;
            const float dx = 2.5f / drive / static_cast<float> (steps);     // v runs from 0 to 2.5, past every flat start
            int notOdd = 0, above = 0, notLinear = 0, notFlat = 0, jumps = 0, inKnee = 0;
            double worst = 0.0, worstFall = 0.0;
            float prev = 0.0f;

            for (int i = 0; i <= steps; ++i)
            {
                const float x = dx * static_cast<float> (i);
                const float v = x * drive;
                const float y = SoftClip::shape (x, s, t);

                notOdd += SoftClip::shape (-x, s, t) != -y;
                above += ! (y <= 1.0f);
                notLinear += v <= v0 && y != v;                     // exactly drive * x below the knee
                notFlat += v >= flatFrom && y != 1.0f;              // exactly the ceiling from v0 + 2k on
                inKnee += v > v0 && v < flatFrom;
                worstFall = std::max (worstFall, static_cast<double> (prev - y));
                jumps += y - prev > drive * dx * 1.001f + 1e-6f;    // continuous: never steeper than the drive
                worst = std::max (worst, std::abs (static_cast<double> (y) - refShape (static_cast<double> (x), s, t)));
                prev = y;
            }

            CHECK_MSG (notOdd == 0 && above == 0 && notLinear == 0 && notFlat == 0 && jumps == 0,
                       "shape %d: odd %d, above %d, linear %d, flat %d, jumps %d", s, notOdd, above, notLinear, notFlat, jumps);
            // Monotonic. Where the knee flattens out, neighbouring floats can come out one rounding step apart.
            CHECK_MSG (worstFall <= kFloatStep, "shape %d falls by %.3g", s, worstFall);
            CHECK (inKnee > steps / 20);
            CHECK_MSG (worst <= 1e-6, "shape %d differs from the specification by %.3g", s, worst);
        }
    }

    const SoftClipTuning t;
    CHECK (SoftClip::shape (0.0f, 1, t) == 0.0f);
    CHECK (SoftClip::shape (1e30f, 0, t) == 1.0f);
    CHECK (SoftClip::shape (-std::numeric_limits<float>::infinity(), 2, t) == -1.0f);
    CHECK_NEAR (SoftClip::shape (0.4f, 1, t), 0.595, 1e-6);    // v = 0.6, t = 0.2: 0.5 + 0.5 * (0.2 - 0.01)
    CHECK (SoftClip::shape (0.3f, 9, t) == SoftClip::shape (0.3f, 2, t) && SoftClip::shape (0.3f, -4, t) == SoftClip::shape (0.3f, 0, t));
}

/** 100 Hz is far below anything the filters do, and so are its harmonics that matter: the output
    is the static curve of the delayed input. Mono at 44.1 kHz, stereo at 96 kHz. */
void testSineFollowsShape()
{
    const SoftClipTuning t;

    for (double fs : { 44100.0, 96000.0 })
    {
        const int n = static_cast<int> (fs * 0.05);

        for (int s = 0; s < 3; ++s)
        {
            for (float level : { 0.25f, 0.7f, 1.0f, 2.0f })
            {
                Audio in { testutil::sine (n, 100.0, fs, level) };
                if (fs > 50000.0)
                    in.push_back (testutil::sine (n, 100.0, fs, 0.6f * level, 1.0));

                const Audio out = run (fs, in, { { 0, true, 1.0f, s } }, 11);
                double worst = 0.0;

                for (size_t ch = 0; ch < in.size(); ++ch)
                    for (int i = 3 * kLatency; i < n; ++i)
                        worst = std::max (worst, static_cast<double> (std::abs (out[ch][static_cast<size_t> (i)]
                                                                               - SoftClip::shape (delayed (in[ch], i, kLatency), s, t))));

                CHECK_MSG (worst <= 1e-3, "fs %.0f shape %d level %.2f: off the curve by %.3g", fs, s, static_cast<double> (level), worst);
            }
        }
    }
}

/** On with mix 0 is only the oversampler's round trip: the delayed input within 0.05 dB up to 10 kHz. */
void testMixZeroIsDelayedInput()
{
    const float amp = 0.9f;     // would clip hard if any of the wet signal got through
    const double tolerance = static_cast<double> (amp) * (std::pow (10.0, 0.05 / 20.0) - 1.0);

    for (double fs : { 44100.0, 96000.0 })
    {
        for (double hz : { 100.0, 1000.0, 5000.0, 10000.0 })
        {
            const int n = 3000;
            const Audio in { testutil::sine (n, hz, fs, amp), testutil::sine (n, hz, fs, amp, 0.7) };
            const Audio out = run (fs, in, { { 0, true, 0.0f, 2 } });
            double worst = 0.0;

            for (size_t ch = 0; ch < in.size(); ++ch)
                for (int i = 3 * kLatency; i < n; ++i)
                    worst = std::max (worst, static_cast<double> (std::abs (out[ch][static_cast<size_t> (i)] - delayed (in[ch], i, kLatency))));

            CHECK_MSG (worst <= tolerance, "fs %.0f, %.0f Hz: %.3g away from the delayed input", fs, hz, worst);
        }
    }
}

/** Off is a bit-exact delay of latency() samples, at every rate, mono and stereo. The latency is
    the same number whatever the rate and the settings, and an impulse shows it on and off. */
void testOffDelayAndLatency()
{
    for (double fs : kRates)
    {
        for (int numCh = 1; numCh <= 2; ++numCh)
        {
            SoftClip clip;
            clip.prepare (fs, numCh, kMaxBlock, {});
            CHECK (clip.latency() == kLatency);
            clip.setParams (true, 1.0f, 2);
            CHECK (clip.latency() == kLatency);

            Audio noise, impulse;
            for (int ch = 0; ch < numCh; ++ch)
            {
                noise.push_back (testutil::noise (1500, static_cast<uint32_t> (20 + ch)));
                impulse.push_back (std::vector<float> (300, 0.0f));
                impulse.back()[static_cast<size_t> (5 + ch)] = 0.01f;      // small: inside the linear part of every shape
            }

            const Audio off = run (fs, noise, { { 0, false, 1.0f, 2 } }, 3);
            const Audio impulseOff = run (fs, impulse, { { 0, false, 1.0f, 1 } });
            const Audio impulseOn = run (fs, impulse, { { 0, true, 1.0f, 1 } });

            for (int ch = 0; ch < numCh; ++ch)
            {
                const size_t c = static_cast<size_t> (ch);
                int wrong = 0, wrongImpulse = 0;
                size_t peakAt = 0;

                for (int i = 0; i < 1500; ++i)
                    wrong += off[c][static_cast<size_t> (i)] != delayed (noise[c], i, kLatency);

                for (size_t i = 0; i < 300; ++i)
                {
                    wrongImpulse += impulseOff[c][i] != (i == static_cast<size_t> (5 + ch + kLatency) ? 0.01f : 0.0f);
                    if (std::abs (impulseOn[c][i]) > std::abs (impulseOn[c][peakAt]))
                        peakAt = i;
                }

                CHECK_MSG (wrong == 0 && wrongImpulse == 0, "fs %.0f ch %d: off is not an exact delay", fs, ch);
                CHECK (peakAt == static_cast<size_t> (5 + ch + kLatency));
                // Drive 1.5 times the centre of the round trip's impulse response, which is a little under 1.
                CHECK (impulseOn[c][peakAt] > 0.012f && impulseOn[c][peakAt] <= 0.015f);
            }
        }
    }
}

/** Switching on and off against a run that was on all along (`ref`) and the delayed input (clean):
    clean until the fade opens, exactly the crossfade law during it, exactly `ref` once on, exactly
    clean again once off. And no sample-to-sample step beyond what the two signals and the fade's
    own slope allow. The second call uses other filter and fade tunings. */
void testSwitch (double fs, const SoftClipTuning& tuning, int latency)
{
    const int fade = static_cast<int> (std::lround (static_cast<double> (tuning.switchFadeSec) * fs));
    const int warm = 2 * latency;       // the cleared filters fill up before the fade opens
    const int t0 = 1500, t1 = t0 + warm + fade + 1500, total = t1 + fade + 1500;

    const Audio in { testutil::sine (total, 100.0, fs, 0.9f) };
    const Audio out = run (fs, in, { { 0, false, 1.0f, 1 }, { t0, true, 1.0f, 1 }, { t1, false, 1.0f, 1 } }, 5, kMaxBlock, tuning);
    const Audio ref = run (fs, in, { { 0, true, 1.0f, 1 } }, 0, kMaxBlock, tuning);

    int notClean = 0, notProcessed = 0;
    double worstFade = 0.0, worstStep = 0.0, ownStep = 0.0, gap = 0.0;

    for (int i = 1; i < total; ++i)
    {
        const size_t k = static_cast<size_t> (i);
        const double c = delayed (in[0], i, latency), p = ref[0][k], y = out[0][k];
        const int pos = i < t1 ? std::clamp (i - (t0 + warm) + 1, 0, fade) : std::max (0, fade - 1 - (i - t1));

        if (pos == 0)           notClean += y != c;
        else if (pos == fade)   notProcessed += y != p;
        else                    worstFade = std::max (worstFade, std::abs (y - (c + static_cast<double> (pos) / fade * (p - c))));

        worstStep = std::max (worstStep, std::abs (y - static_cast<double> (out[0][k - 1])));
        ownStep = std::max ({ ownStep, std::abs (c - static_cast<double> (delayed (in[0], i - 1, latency))), std::abs (p - static_cast<double> (ref[0][k - 1])) });
        gap = std::max (gap, std::abs (p - c));
    }

    CHECK (gap > 0.1);          // the two signals really differ, so the fade has something to hide
    CHECK_MSG (notClean == 0 && notProcessed == 0, "fs %.0f: %d samples not clean, %d not processed", fs, notClean, notProcessed);
    CHECK_MSG (worstFade <= 1e-6, "fs %.0f: %.3g off the crossfade law", fs, worstFade);
    CHECK_MSG (worstStep <= ownStep + gap / fade + 1e-6, "fs %.0f: step %.4g, the signals allow %.4g", fs, worstStep, ownStep + gap / fade);
}

/** Mix and shape changes glide with the time constant paramSmoothSec (10 ms) instead of jumping.
    A constant input shows the mix and the curve directly. A setting acts at the 4x rate, between the
    two filter passes, so it is heard after the down pass's share of the latency: 37 - (2 * 31 + 11) / 4
    = 18.75 samples. */
void testGlide()
{
    const double fs = 48000.0;
    const int tau = 480, heardAfter = 19, t0 = 1000, t1 = 25000, total = 49000;
    const SoftClipTuning t;
    const double dry = 0.4, mid = 0.595, high = 0.64;      // by hand: Mid as above; High 0.8 - 0.8^2 / 4
    const Audio in { std::vector<float> (static_cast<size_t> (total), 0.4f) };
    const Audio out = run (fs, in, { { 0, true, 0.0f, 1 }, { t0, true, 1.0f, 1 }, { t1, true, 1.0f, 2 } }, 9);
    const auto at = [&] (int i) { return static_cast<double> (out[0][static_cast<size_t> (i)]); };

    CHECK_NEAR (at (t0 - 1), dry, 1e-6);
    CHECK_NEAR (at (t0 + heardAfter + tau), dry + (mid - dry) * (1.0 - std::exp (-1.0)), 2e-4);
    CHECK_NEAR (at (t1 - 1), mid, 1e-6);
    CHECK_NEAR (at (total - 1), high, 1e-6);
    CHECK_NEAR (at (total - 1), SoftClip::shape (0.4f, 2, t), 1e-6);

    double worstStep = 0.0;
    for (int i = t0; i < total; ++i)
        worstStep = std::max (worstStep, std::abs (at (i) - at (i - 1)));
    CHECK_MSG (worstStep <= 2.0 * (mid - dry) / tau, "a setting jumped: step %.3g", worstStep);    // a jump would be 0.195 or 0.045
}

/** Any split into blocks gives bit-identical output, through every kind of switch: on from off, a
    fade turned round half way, a warm-up given up, and setting changes during a fade. Each channel
    of a stereo run equals a mono run of it. */
void testBlockSizeInvariance()
{
    const double fs = 48000.0;      // fade 960 samples, warm-up 74
    const int total = 12000;
    const Audio in { testutil::noise (total, 3, 0.9f), testutil::sine (total, 997.0, fs, 1.4f) };
    const std::vector<Event> events {
        { 0, false, 0.5f, 1 },    { 700, true, 0.5f, 1 },   { 2600, true, 1.0f, 2 },  { 4200, false, 1.0f, 2 },
        { 4500, true, 0.3f, 0 },  { 6500, false, 0.3f, 0 }, { 8000, true, 0.8f, 1 },  { 8030, false, 0.8f, 1 },
        { 8040, true, 0.8f, 2 },  { 8300, true, 0.0f, 0 },  { 10000, false, 0.0f, 0 },
    };

    const Audio ref = run (fs, in, events);
    CHECK (testutil::maxAbs (ref[0]) > 0.5 && testutil::maxAbs (ref[1]) > 0.5);

    for (uint32_t seed : { 1u, 2u, 3u })
    {
        const Audio split = run (fs, in, events, seed);
        CHECK (testutil::identical (split[0], ref[0]) && testutil::identical (split[1], ref[1]));
    }

    const Audio single = run (fs, in, events, 4, 1);       // prepared for, and fed, one sample at a time
    const Audio pieces = run (fs, in, events, 0, 64);      // long calls that the module cuts up itself
    CHECK (testutil::identical (single[0], ref[0]) && testutil::identical (single[1], ref[1]));
    CHECK (testutil::identical (pieces[0], ref[0]) && testutil::identical (pieces[1], ref[1]));

    for (size_t ch = 0; ch < 2; ++ch)
        CHECK (testutil::identical (run (fs, { in[ch] }, events, 6)[0], ref[ch]));
}

void testNoAllocation()
{
    SoftClip clip;
    clip.prepare (48000.0, 2, kMaxBlock, {});
    Audio buffer { testutil::noise (4000, 1), testutil::noise (4000, 2) };
    float* ptrs[2] = { buffer[0].data(), buffer[1].data() };
    long allocations = 0;

    {
        AllocGuard guard;
        const Event steps[] = { { 1, false, 0.0f, 0 }, { 300, true, 1.0f, 1 }, { 4000, true, 0.5f, 2 }, { 17, false, 0.5f, 2 },
                                { 512, true, 0.2f, 0 }, { 2000, false, 0.2f, 0 }, { 512, true, 1.0f, 2 } };
        for (const Event& s : steps)    // pos is the block length here
        {
            clip.setParams (s.on, s.mix, s.shape);
            clip.process (ptrs, s.pos);
            clip.process (ptrs, 0);
        }
        (void) clip.latency();
        (void) SoftClip::shape (0.7f, 1, {});
        allocations = guard.count();
    }

    CHECK (allocations == 0);
}

/** Silence gives exact silence, the state empties to exact zero behind a signal (also with a glide
    still under way), and huge input stays finite. */
void testSilenceAndExtremes()
{
    const double fs = 44100.0;
    const int total = 4000, quietFrom = 3000;

    const Audio zeros (2, std::vector<float> (static_cast<size_t> (total), 0.0f));
    const Audio fromZeros = run (fs, zeros, { { 0, true, 0.7f, 1 }, { 500, false, 0.7f, 1 }, { 600, true, 1.0f, 2 } }, 2);
    CHECK (testutil::maxAbs (fromZeros[0]) == 0.0 && testutil::maxAbs (fromZeros[1]) == 0.0);

    Audio burst { testutil::noise (total, 8, 0.9f), testutil::noise (total, 9, 1e12f) };
    for (auto& channel : burst)
        std::fill (channel.begin() + quietFrom, channel.end(), 0.0f);

    const Audio out = run (fs, burst, { { 0, false, 1.0f, 1 }, { 1000, true, 1.0f, 1 }, { 2990, true, 0.4f, 2 } }, 4);
    const Audio wetOnly = run (fs, burst, { { 0, true, 1.0f, 2 } });

    for (size_t ch = 0; ch < 2; ++ch)
    {
        int notFinite = 0, notZero = 0;
        for (int i = 0; i < total; ++i)
        {
            notFinite += ! std::isfinite (out[ch][static_cast<size_t> (i)]) || ! std::isfinite (wetOnly[ch][static_cast<size_t> (i)]);
            notZero += i >= quietFrom + 2 * kLatency && (out[ch][static_cast<size_t> (i)] != 0.0f || wetOnly[ch][static_cast<size_t> (i)] != 0.0f);
        }
        CHECK_MSG (notFinite == 0 && notZero == 0, "ch %d: %d not finite, %d not zero after the signal", static_cast<int> (ch), notFinite, notZero);
    }

    // The wet signal never leaves the ceiling at the 4x rate; coming down, the filters can ring a little over it.
    CHECK_MSG (testutil::maxAbs (wetOnly[1]) < 2.0, "1e12 in gives %.3g out", testutil::maxAbs (wetOnly[1]));
}

void reportSpeed()
{
    const double fs = 48000.0;
    const int total = 4 * 48000;
    SoftClip clip;
    clip.prepare (fs, 2, kMaxBlock, {});
    clip.setParams (true, 1.0f, 1);
    Audio buffer { testutil::noise (total, 1, 0.9f), testutil::noise (total, 2, 0.9f) };

    const auto start = std::chrono::steady_clock::now();
    for (int pos = 0; pos < total; pos += kMaxBlock)
    {
        float* ptrs[2] = { buffer[0].data() + pos, buffer[1].data() + pos };
        clip.process (ptrs, std::min (kMaxBlock, total - pos));
    }
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
    std::printf ("timing: stereo 48 kHz, on: %.0f ns per frame, %.0fx real time\n", 1e9 * seconds / total, (total / fs) / seconds);
}

} // namespace

int main()
{
    testShapeCurve();
    testSineFollowsShape();
    testMixZeroIsDelayedInput();
    testOffDelayAndLatency();
    testSwitch (44100.0, {}, kLatency);

    SoftClipTuning other;           // half-bands of 31 and 15 taps: 15 + (7 + 1) / 2 = 19
    other.halfbandTaps1 = 31;  other.halfbandTaps2 = 15;  other.switchFadeSec = 0.005f;
    testSwitch (96000.0, other, 19);

    testGlide();
    testBlockSizeInvariance();
    testNoAllocation();
    testSilenceAndExtremes();
    reportSpeed();
    return testutil::finish ("test_softclip");
}
