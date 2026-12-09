// Tests for the engine, lufsmaxx::Limiter (docs/DESIGN.md, "Limiter"): the stages wired together,
// Gain and Output, the dry path for Bypass and Delta, the latency and the meters.

#include "TestUtil.h"

#include <cstdlib>

#include "lufsmaxx/Limiter.h"
#include "lufsmaxx/Tuning.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>

using namespace lufsmaxx;

namespace {

constexpr int kMaxBlock = 512;
constexpr double kTwoPi = 6.283185307179586;

using Signal = std::vector<std::vector<float>>;     // [channel][sample]

int toSamples (double seconds, double fs) { return static_cast<int> (std::lround (seconds * fs)); }
int length (const Signal& x) { return static_cast<int> (x[0].size()); }
Signal zeros (int numCh, int n) { return Signal (static_cast<size_t> (numCh), std::vector<float> (static_cast<size_t> (n), 0.0f)); }
float at (const std::vector<float>& x, int i) { return x[static_cast<size_t> (i)]; }
double level (const Settings& s) { return std::pow (10.0, static_cast<double> (s.outputDb) / 20.0); }

void addSine (std::vector<float>& x, double freq, double fs, float amp, double phase = 0.0)
{
    const auto s = testutil::sine (static_cast<int> (x.size()), freq, fs, amp, phase);
    for (size_t i = 0; i < x.size(); ++i) x[i] += s[i];
}

void scaleToPeak (Signal& x, double peakDb)
{
    double peak = 0.0;
    for (const auto& ch : x) peak = std::max (peak, testutil::maxAbs (ch));
    const auto scale = static_cast<float> (std::pow (10.0, peakDb / 20.0) / peak);
    for (auto& ch : x) for (auto& v : ch) v *= scale;
}

/** 120 BPM: kick on every beat, snare on 2 and 4, hats on every 16th, a 55 Hz bass. Loudest sample peakDb. */
Signal drumLoop (double fs, int numCh, double seconds, double peakDb, uint32_t seed)
{
    const int total = toSamples (seconds, fs);
    const int sixteenth = toSamples (0.125, fs);
    Signal x = zeros (numCh, total);

    for (int c = 0; c < numCh; ++c)
    {
        std::mt19937 rng (seed + static_cast<uint32_t> (c));
        std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
        auto& ch = x[static_cast<size_t> (c)];
        addSine (ch, 55.0, fs, 0.35f, 0.4 * c);

        for (int step = 0; step * sixteenth < total; ++step)
        {
            const int start = step * sixteenth;
            double phase = 0.0;
            float previous = 0.0f;
            for (int i = start; i < std::min (total, start + 4 * sixteenth); ++i)
            {
                const double t = (i - start) / fs;
                float v = 0.0f;
                if (step % 4 == 0)
                {
                    phase += kTwoPi * (50.0 + 110.0 * std::exp (-t / 0.03)) / fs;
                    v += static_cast<float> (std::sin (phase) * std::exp (-t / 0.25));
                }
                if (step % 8 == 4)
                    v += static_cast<float> ((0.5 * std::sin (kTwoPi * 190.0 * t) + 0.6 * uni (rng)) * std::exp (-t / 0.09));
                const float n = uni (rng);
                v += static_cast<float> (0.3 * (n - previous) * std::exp (-t / 0.02));
                previous = n;
                ch[static_cast<size_t> (i)] += v;
            }
        }
    }

    scaleToPeak (x, peakDb);
    return x;
}

Signal noiseSignal (double fs, int numCh, double seconds, float amp, uint32_t seed)
{
    Signal x;
    for (int c = 0; c < numCh; ++c)
        x.push_back (testutil::noise (toSamples (seconds, fs), seed + static_cast<uint32_t> (c), amp));
    return x;
}

/** A low, a middle and a high tone together; the high ones make inter-sample peaks. */
Signal tones (double fs, int numCh, double seconds, double peakDb)
{
    Signal x = zeros (numCh, toSamples (seconds, fs));
    for (int c = 0; c < numCh; ++c)
    {
        auto& ch = x[static_cast<size_t> (c)];
        addSine (ch, 41.0, fs, 0.5f, 0.3 * c);
        addSine (ch, 997.0, fs, 0.3f);
        addSine (ch, 11025.0 + 7.0, fs, 0.3f, 0.785);
        addSine (ch, 15013.0, fs, 0.2f, 1.1 * c);
    }
    scaleToPeak (x, peakDb);
    return x;
}

/** Every option on, at middle values. */
Settings everythingOn()
{
    Settings s;
    s.gainDb = 8.0f;
    s.outputDb = -0.3f;
    s.truePeak = true;
    s.character = 5.0f;
    s.style = 2;
    s.liftOn = true;
    s.liftDb = 5.0f;
    s.softClipOn = true;
    s.softClipMix = 0.5f;
    s.softClipShape = 1;
    s.punchOn = true;
    s.punch = 1.0f;
    s.stereoIndTransient = 0.5f;
    s.stereoIndSustain = 0.2f;
    s.dcFilter = true;
    return s;
}

/** Any combination of the controls, Bypass and Delta excluded. */
Settings randomSettings (std::mt19937& rng)
{
    std::uniform_real_distribution<float> u (0.0f, 1.0f);
    Settings s;
    s.gainDb = 20.0f * u (rng);
    s.outputDb = -20.0f * u (rng) * u (rng);
    s.truePeak = u (rng) < 0.5f;
    s.character = 10.0f * u (rng);
    s.style = static_cast<int> (rng() % 4);
    s.liftOn = u (rng) < 0.5f;
    s.liftDb = 10.0f * u (rng);
    s.softClipOn = u (rng) < 0.5f;
    s.softClipMix = u (rng);
    s.softClipShape = static_cast<int> (rng() % 3);
    s.punchOn = u (rng) < 0.5f;
    s.punch = 2.0f * u (rng);
    s.stereoIndTransient = u (rng);
    s.stereoIndSustain = u (rng);
    s.dcFilter = u (rng) < 0.5f;
    return s;
}

bool metersSane (const MeterFrame& m)
{
    bool ok = std::isfinite (m.catchReductionDb) && m.catchReductionDb >= 0.0f
           && std::isfinite (m.totalReductionDb) && m.totalReductionDb >= 0.0f
           && std::isfinite (m.liftDb) && m.liftDb >= 0.0f && m.speed >= 0.0f && m.speed <= 1.0f;
    for (int b = 0; b < kNumBands; ++b)
        ok = ok && std::isfinite (m.bandReductionDb[b]) && m.bandReductionDb[b] >= 0.0f;
    for (int c = 0; c < kMaxChannels; ++c)
        ok = ok && std::isfinite (m.inputPeak[c]) && std::isfinite (m.outputPeak[c]);
    return ok;
}

/** Processes x[begin, end) in place: one call for the whole range when blockSeed is 0 (far more than
    maxBlockSize, so the engine must split it), else random blocks. */
void processRange (Limiter& lim, Signal& x, int begin, int end, const Settings& s, uint32_t blockSeed,
                   long* allocations = nullptr, bool* metersOk = nullptr)
{
    const auto call = [&] (int offset, int n)
    {
        float* io[2] = { x.front().data() + offset, x.back().data() + offset };
        testutil::AllocGuard guard;
        lim.process (io, n, s);
        if (allocations != nullptr) *allocations += guard.count();
        if (metersOk != nullptr) *metersOk = *metersOk && metersSane (lim.meters());
    };

    if (blockSeed == 0)
        call (begin, end - begin);
    else
        testutil::forRandomBlocks (end - begin, kMaxBlock, blockSeed, [&] (int offset, int n) { call (begin + offset, n); });
}

Signal render (double fs, const Signal& in, const Settings& s, uint32_t blockSeed = 0, bool* metersOk = nullptr,
               const Tuning& tuning = fittedTuning())
{
    Limiter lim;
    lim.setTuning (tuning);
    lim.prepare (fs, static_cast<int> (in.size()), kMaxBlock);
    Signal x = in;
    processRange (lim, x, 0, length (x), s, blockSeed, nullptr, metersOk);
    return x;
}

int latencyAt (double fs)
{
    Limiter lim;
    lim.prepare (fs, 2, kMaxBlock);
    return lim.latencySamples();
}

/** Reference true peak: the largest magnitude of x interpolated 8x with a Hann-windowed sinc of 64 taps
    per phase, in double precision. 4x would read peaks near Nyquist low by up to ~0.7 dB. */
double truePeak8x (const std::vector<float>& x)
{
    constexpr int kHalf = 32;
    constexpr int kOver = 8;
    double h[kOver][2 * kHalf] = {};
    for (int p = 1; p < kOver; ++p)
        for (int k = -kHalf + 1; k <= kHalf; ++k)
        {
            const double t = static_cast<double> (p) / kOver - k;     // distance from tap k to the point
            const double sinc = std::sin (kTwoPi / 2 * t) / (kTwoPi / 2 * t);
            h[p][k + kHalf - 1] = sinc * (0.5 + 0.5 * std::cos (kTwoPi / 2 * t / kHalf));
        }

    double peak = testutil::maxAbs (x);
    const int n = static_cast<int> (x.size());
    for (int i = kHalf - 1; i + kHalf < n; ++i)
        for (int p = 1; p < kOver; ++p)
        {
            double v = 0.0;
            for (int k = -kHalf + 1; k <= kHalf; ++k)
                v += static_cast<double> (at (x, i + k)) * h[p][k + kHalf - 1];
            peak = std::max (peak, std::abs (v));
        }
    return peak;
}

//==================================================================================================

/** An impulse comes out latencySamples() late at every rate, with any setting, and the latency is the
    sum of the stages' latencies. */
void testLatency()
{
    std::vector<Settings> variants (6);
    variants[1].gainDb = 20.0f; variants[1].outputDb = -6.0f;
    variants[2].liftOn = true; variants[2].liftDb = 10.0f; variants[2].softClipOn = true; variants[2].softClipMix = 1.0f; variants[2].softClipShape = 2;
    variants[3].punchOn = true; variants[3].punch = 2.0f; variants[3].truePeak = true; variants[3].dcFilter = true;
    variants[4].character = 10.0f; variants[4].style = 3; variants[4].stereoIndTransient = 1.0f; variants[4].stereoIndSustain = 1.0f;
    variants[5] = everythingOn();

    for (const double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const Tuning& t = fittedTuning();     // what a Limiter starts from
        Lift lift; lift.prepare (fs, 2, kMaxBlock, t.lift);
        SoftClip clip; clip.prepare (fs, 2, kMaxBlock, t.softClip);
        MultibandStage multiband; multiband.prepare (fs, 2, kMaxBlock, t.multiband);
        Punch punch; punch.prepare (fs, 2, kMaxBlock, t.multiband.punch);
        CatchLimiter catcher; catcher.prepare (fs, 2, kMaxBlock, t.catchLimiter);
        const int expected = lift.latency() + clip.latency() + multiband.latency() + punch.latency() + catcher.latency();

        const int latency = latencyAt (fs);
        CHECK_MSG (latency == expected, "latency %d, stages add up to %d at %.0f Hz", latency, expected, fs);
        std::printf ("latency at %.0f Hz: %d samples (%.2f ms)\n", fs, latency, 1000.0 * latency / fs);

        const int pos = 1000;
        for (size_t v = 0; v < variants.size(); ++v)
        {
            Signal x = zeros (2, pos + latency + 2000);
            x[0][static_cast<size_t> (pos)] = 0.02f;
            x[1][static_cast<size_t> (pos)] = -0.02f;
            const Signal out = render (fs, x, variants[v], 0);

            for (int c = 0; c < 2; ++c)
            {
                const auto& ch = out[static_cast<size_t> (c)];
                const auto peakAt = static_cast<int> (std::max_element (ch.begin(), ch.end(), [] (float a, float b) { return std::abs (a) < std::abs (b); }) - ch.begin());
                CHECK_MSG (peakAt == pos + latency, "impulse at %d, expected %d (%.0f Hz, variant %zu)", peakAt, pos + latency, fs, v);
            }
        }
    }
}

/** A Limiter starts from fittedTuning(), which is not the struct defaults; setTuning() replaces it. */
void testFittedTuning()
{
    const Tuning& fitted = fittedTuning();
    const Tuning structDefaults;
    CHECK (&fitted == &fittedTuning());     // one instance, built once
    CHECK (fitted.multiband.selector.indexFloor != structDefaults.multiband.selector.indexFloor);
    CHECK (fitted.multiband.crossover.freqHz[1] != structDefaults.multiband.crossover.freqHz[1]);
    CHECK (fitted.softClip.halfbandTaps1 != structDefaults.softClip.halfbandTaps1);
    CHECK (fitted.multiband.family.count == structDefaults.multiband.family.count);

    Limiter lim;
    CHECK (std::memcmp (&lim.tuning(), &fitted, sizeof (Tuning)) == 0);
    lim.setTuning (structDefaults);
    CHECK (std::memcmp (&lim.tuning(), &structDefaults, sizeof (Tuning)) == 0);

    // The struct defaults give the latency their stages add up to, which differs from the fitted one.
    const double fs = 48000.0;
    Lift lift; lift.prepare (fs, 2, kMaxBlock, structDefaults.lift);
    SoftClip clip; clip.prepare (fs, 2, kMaxBlock, structDefaults.softClip);
    MultibandStage multiband; multiband.prepare (fs, 2, kMaxBlock, structDefaults.multiband);
    Punch punch; punch.prepare (fs, 2, kMaxBlock, structDefaults.multiband.punch);
    CatchLimiter catcher; catcher.prepare (fs, 2, kMaxBlock, structDefaults.catchLimiter);
    const int expected = lift.latency() + clip.latency() + multiband.latency() + punch.latency() + catcher.latency();
    lim.prepare (fs, 2, kMaxBlock);
    CHECK_MSG (lim.latencySamples() == expected, "latency %d with the struct defaults, stages add up to %d",
               lim.latencySamples(), expected);
    CHECK (lim.latencySamples() != latencyAt (fs));
}

/** No sample above the Output level, for random settings and hot material. */
void testCeiling()
{
    const double fs = 48000.0;
    std::mt19937 rng (2024);
    const Signal material[] = { noiseSignal (fs, 2, 1.5, 10.0f, 21), tones (fs, 2, 1.5, 12.0), drumLoop (fs, 2, 1.5, 14.0, 5) };
    const char* const names[] = { "noise +20 dB", "tones +12 dB", "drum loop +14 dB" };

    for (int m = 0; m < 3; ++m)
    {
        double worstDb = -100.0;
        for (int k = 0; k < 3; ++k)
        {
            Settings s = randomSettings (rng);
            if (k == 0) { s.gainDb = 20.0f; s.outputDb = -0.1f; }
            bool metersOk = true;
            const Signal out = render (fs, material[m], s, k == 1 ? 0u : static_cast<uint32_t> (k + 7), &metersOk);
            const double peak = std::max (testutil::maxAbs (out[0]), testutil::maxAbs (out[1]));
            const double limit = level (s);
            CHECK_MSG (peak <= limit * 1.000001, "%s: peak %.7f above the output level %.7f", names[m], peak, limit);
            CHECK (metersOk);
            worstDb = std::max (worstDb, testutil::toDb (peak / limit));
        }
        std::printf ("ceiling, %s: closest %.4f dB re the output level\n", names[m], worstDb);
    }
}

/** With True Peak on and the default tuning, the reference true peak (8x) stays within 0.3 dB of the
    Output level, at 44.1 and 48 kHz, where the top of the band is closest to Nyquist. The old default
    (4x, 12 taps per phase) let a drum loop through 1.9 dB over. */
void testTruePeak()
{
    const char* const names[] = { "noise +20 dB", "tones +6 dB", "drum loop +10 dB" };
    double worstDb[3] = { -100.0, -100.0, -100.0 };

    Settings plain;
    plain.truePeak = true;
    plain.outputDb = -1.0f;
    Settings full = everythingOn();
    full.gainDb = 12.0f;

    for (const double fs : { 44100.0, 48000.0 })
    {
        const Signal material[] = { noiseSignal (fs, 2, 1.0, 10.0f, 31), tones (fs, 2, 1.0, 6.0), drumLoop (fs, 2, 1.0, 10.0, 9) };
        for (int m = 0; m < 3; ++m)
            for (const Settings& s : { plain, full })
            {
                const Signal out = render (fs, material[m], s);
                const double overDb = testutil::toDb (std::max (truePeak8x (out[0]), truePeak8x (out[1])) / level (s));
                CHECK_MSG (overDb <= 0.3, "%s at %.0f Hz: true peak %.3f dB over the output level", names[m], fs, overDb);
                worstDb[m] = std::max (worstDb[m], overDb);
            }
    }

    std::printf ("true peak, fitted tuning, worst re the output level: noise %.3f dB, tones %.3f dB, drum loop %.3f dB\n",
                 worstDb[0], worstDb[1], worstDb[2]);
}

/** The multiband stage holds the ceiling itself, so with Punch off the catch limiter is left (next to)
    nothing even on a drum loop driven 20 dB in with part-linked channels. (Punch, after the stage, is
    meant to give it work: see testPunch.) */
void testCatchIdle()
{
    for (const double fs : { 44100.0, 48000.0 })
    {
        const Signal in = drumLoop (fs, 2, 2.0, 0.0, 7);
        Settings s;
        s.gainDb = 20.0f;
        s.outputDb = 0.0f;
        s.stereoIndTransient = 0.6f;

        Limiter lim;
        lim.prepare (fs, 2, kMaxBlock);
        Signal x = in;
        float catchDb = 0.0f, bandDb = 0.0f;
        testutil::forRandomBlocks (length (x), kMaxBlock, 12, [&] (int offset, int n)
        {
            processRange (lim, x, offset, offset + n, s, 0);
            catchDb = std::max (catchDb, lim.meters().catchReductionDb);
            for (int b = 0; b < kNumBands; ++b)
                bandDb = std::max (bandDb, lim.meters().bandReductionDb[b]);
        });
        CHECK_MSG (catchDb <= 0.001f && bandDb > 10.0f, "%.0f Hz: catch reduction up to %.4f dB, band reduction %.2f dB",
                   fs, static_cast<double> (catchDb), static_cast<double> (bandDb));
    }
}

/** Pink noise (Kellet's three-pole filter on white noise), the loudest sample peakDb. */
Signal pinkNoise (double fs, int numCh, double seconds, double peakDb, uint32_t seed)
{
    Signal x = zeros (numCh, toSamples (seconds, fs));
    for (int c = 0; c < numCh; ++c)
    {
        std::mt19937 rng (seed + static_cast<uint32_t> (c));
        std::normal_distribution<double> white (0.0, 1.0);
        double b0 = 0.0, b1 = 0.0, b2 = 0.0;
        for (auto& v : x[static_cast<size_t> (c)])
        {
            const double w = white (rng);
            b0 = 0.99765 * b0 + 0.0990460 * w;
            b1 = 0.96300 * b1 + 0.2965164 * w;
            b2 = 0.57000 * b2 + 1.0526913 * w;
            v = static_cast<float> (b0 + b1 + b2 + 0.1848 * w);
        }
    }
    scaleToPeak (x, peakDb);
    return x;
}

/** Punch lifts attacks after the limiter, only near the ceiling, and the catch limiter takes the peaks
    back, so dense limited material comes out louder (the reference: pink noise over the ceiling
    +1.3 dB above its input level at Punch 100 %). Pink noise 4 dB over the ceiling: Punch 100 % raises
    the output RMS against Punch off and no sample passes the Output level. Quiet material (a -20 dBFS
    click on a -40 dB bed) comes out the same, bit for bit, with Punch on or off.

    The detector constants are the fitted ones except sensitivityDb, 3 dB here: the fitted 8.31 dB was
    fitted with Punch in front of the limiter, where noise peaks are not yet squashed, and does not
    trigger on limited noise at all. With the shipped tuning the noise must at least not get quieter
    (Punch in front of the limiter took 2.4 dB off it). */
void testPunch()
{
    const double fs = 48000.0;
    const Signal noise = pinkNoise (fs, 2, 2.0, 4.0, 91);

    Tuning reacting = fittedTuning();
    reacting.multiband.punch.sensitivityDb = 3.0f;

    Settings off;
    off.outputDb = -0.1f;
    Settings on = off;
    on.punchOn = true;
    on.punch = 1.0f;

    const int from = latencyAt (fs) + toSamples (0.5, fs);
    const auto rmsDb = [&] (const Signal& x)
    {
        double sum = 0.0;
        long count = 0;
        for (const auto& ch : x)
            for (int i = from; i < length (x); ++i, ++count)
                sum += static_cast<double> (at (ch, i)) * at (ch, i);
        return 10.0 * std::log10 (sum / static_cast<double> (count));
    };
    const auto peakOf = [] (const Signal& x) { return std::max (testutil::maxAbs (x[0]), testutil::maxAbs (x[1])); };

    bool metersOk = true;
    const Signal plain = render (fs, noise, off, 0, nullptr, reacting);
    const Signal punched = render (fs, noise, on, 5, &metersOk, reacting);
    const double liftDb = rmsDb (punched) - rmsDb (plain);
    CHECK (metersOk);
    CHECK_MSG (liftDb > 0.2, "pink noise +4 dB: Punch 100 %% changes the RMS by %+.3f dB", liftDb);
    CHECK_MSG (peakOf (punched) <= level (on) * 1.000001, "pink noise +4 dB, Punch 100 %%: peak %.7f above the output level %.7f",
               peakOf (punched), level (on));

    // The catch limiter does the work Punch gives it, and none without it.
    float catchDb[2] = {};
    for (const bool punchOn : { false, true })
    {
        Limiter lim;
        lim.setTuning (reacting);
        lim.prepare (fs, 2, kMaxBlock);
        Signal x = noise;
        processRange (lim, x, toSamples (0.5, fs), length (x), punchOn ? on : off, 0);
        catchDb[punchOn ? 1 : 0] = lim.meters().catchReductionDb;
    }
    CHECK_MSG (catchDb[0] <= 0.001f && catchDb[1] > 0.5f, "catch reduction %.4f dB with Punch off, %.4f dB on",
               static_cast<double> (catchDb[0]), static_cast<double> (catchDb[1]));

    // The shipped tuning: never quieter, never over.
    const Signal fittedPlain = render (fs, noise, off);
    const Signal fittedPunched = render (fs, noise, on, 6);
    const double fittedLiftDb = rmsDb (fittedPunched) - rmsDb (fittedPlain);
    CHECK_MSG (fittedLiftDb > -0.01, "fitted tuning: Punch 100 %% changes the RMS by %+.3f dB", fittedLiftDb);
    CHECK (peakOf (fittedPunched) <= level (on) * 1.000001);

    // Quiet material: the gate stays shut, however eager the detector.
    Signal quiet = noiseSignal (fs, 2, 1.0, 0.01f, 93);
    for (auto& ch : quiet) ch[static_cast<size_t> (toSamples (0.5, fs))] = 0.1f;
    on.punch = 2.0f;
    const Signal quietOff = render (fs, quiet, off, 0, nullptr, reacting);
    const Signal quietOn = render (fs, quiet, on, 7, nullptr, reacting);
    CHECK (testutil::identical (quietOff[0], quietOn[0]) && testutil::identical (quietOff[1], quietOn[1]));

    std::printf ("punch: pink noise +4 dB, Punch 100 %%: RMS %+.2f dB against off (sensitivity 3 dB), %+.2f dB (fitted), "
                 "peak %.4f dB re the output level\n", liftDb, fittedLiftDb, testutil::toDb (peakOf (punched) / level (on)));
}

/** Punch's drive (tuning.multiband.punch.driveMaxDb > 0), in the engine: the latency grows by the
    drive's look-ahead (where the band path is the longer one) and does not depend on the Punch switch;
    hot noise comes out louder than with Punch on and no drive, and never above the Output level; random
    blocks give the same bits. */
void testPunchDrive()
{
    const double fs = 48000.0;
    const Signal noise = pinkNoise (fs, 2, 2.0, 4.0, 95);

    // The shipped tuning has a drive of its own, so the comparison is against an explicit no-drive tuning.
    Tuning plainTuning = fittedTuning();
    plainTuning.multiband.punch.driveMaxDb = 0.0f;
    Tuning driven = fittedTuning();
    driven.multiband.punch.driveMaxDb = 6.0f;
    driven.multiband.punch.driveLookaheadSec = 0.01f;

    Settings on;
    on.outputDb = -0.1f;
    on.punchOn = true;
    on.punch = 1.0f;
    Settings off = on;
    off.punchOn = false;

    Limiter a, b;
    a.setTuning (driven);
    a.prepare (fs, 2, kMaxBlock);
    b.setTuning (driven);
    b.prepare (fs, 2, kMaxBlock);
    float x[2][64] = {};
    float* ptr[2] = { x[0], x[1] };
    a.process (ptr, 64, on);
    b.process (ptr, 64, off);
    Limiter undriven;
    undriven.setTuning (plainTuning);
    undriven.prepare (fs, 2, kMaxBlock);
    CHECK (a.latencySamples() == b.latencySamples() && a.latencySamples() >= undriven.latencySamples());

    const int from = a.latencySamples() + toSamples (0.5, fs);
    const auto rmsDb = [&] (const Signal& y)
    {
        double sum = 0.0;
        long count = 0;
        for (const auto& ch : y)
            for (int i = from; i < length (y); ++i, ++count)
                sum += static_cast<double> (at (ch, i)) * at (ch, i);
        return 10.0 * std::log10 (sum / static_cast<double> (count));
    };

    bool metersOk = true;
    const Signal plain = render (fs, noise, on, 0, nullptr, plainTuning);
    const Signal whole = render (fs, noise, on, 0, nullptr, driven);
    const Signal chopped = render (fs, noise, on, 12, &metersOk, driven);
    const double liftDb = rmsDb (whole) - rmsDb (plain);
    const double peak = std::max (testutil::maxAbs (whole[0]), testutil::maxAbs (whole[1]));
    CHECK (metersOk);
    CHECK (testutil::identical (whole[0], chopped[0]) && testutil::identical (whole[1], chopped[1]));
    CHECK_MSG (liftDb > 0.2, "pink noise +4 dB: the drive changes the RMS by %+.3f dB", liftDb);
    CHECK_MSG (peak <= level (on) * 1.000001, "peak %.7f above the output level %.7f", peak, level (on));
    std::printf ("punch drive: pink noise +4 dB, Punch 100 %%, drive up to 6 dB: RMS %+.2f dB against no drive\n", liftDb);
}

/** Switching the DC filter on or off fades the offset in or out: no step in the output. A 100 Hz tone
    with a DC offset, the filter switched at two moments; the largest sample-to-sample change stays
    near the tone's own (a hard switch jumped by the whole offset, 0.05). */
void testDcSwitch()
{
    const double fs = 48000.0;
    Signal in = zeros (2, toSamples (1.6, fs));
    for (auto& ch : in)
    {
        addSine (ch, 100.0, fs, 0.3f);
        for (auto& v : ch) v += 0.05f;
    }

    Settings s;
    s.outputDb = 0.0f;
    const int offAt = toSamples (0.6, fs) + 13, onAt = toSamples (1.1, fs) + 7;

    Limiter lim;
    lim.prepare (fs, 2, kMaxBlock);
    Signal x = in;
    s.dcFilter = true;
    processRange (lim, x, 0, offAt, s, 3);
    s.dcFilter = false;
    processRange (lim, x, offAt, onAt, s, 4);
    s.dcFilter = true;
    processRange (lim, x, onAt, length (x), s, 5);

    const double toneStep = 0.3 * kTwoPi * 100.0 / fs;     // largest change of the tone alone
    double largest = 0.0;
    for (const auto& ch : x)
        for (int i = latencyAt (fs) + toSamples (0.1, fs); i < length (x); ++i)
            largest = std::max (largest, static_cast<double> (std::abs (at (ch, i) - at (ch, i - 1))));
    CHECK_MSG (largest <= 1.2 * toneStep, "DC filter switch: step %.5f, the tone alone moves %.5f", largest, toneStep);
}

/** Gain 0, every option off, quiet material: the output is the input, delayed and scaled by Output. */
void testTransparency()
{
    for (const auto& [fs, numCh] : { std::pair { 48000.0, 2 }, std::pair { 96000.0, 1 } })
    {
        Signal in = noiseSignal (fs, numCh, 1.0, 0.1f, 41);
        for (auto& ch : in) addSine (ch, 230.0, fs, 0.25f);

        Settings s;
        s.outputDb = -3.0f;
        const Signal out = render (fs, in, s, 3);
        const int latency = latencyAt (fs);
        const double g = level (s);

        // The first `latency` samples are compared with silence: the crossover's pre-ringing cancels
        // there only to rounding.
        double worst = 0.0;
        for (int c = 0; c < numCh; ++c)
        {
            const auto& o = out[static_cast<size_t> (c)];
            const auto& x = in[static_cast<size_t> (c)];
            for (int i = 0; i < length (out); ++i)
                worst = std::max (worst, std::abs (static_cast<double> (at (o, i)) - (i < latency ? 0.0 : g * at (x, i - latency))));
        }
        CHECK_MSG (worst <= 1e-5, "transparent setting differs from the delayed input by %.3g (%.0f Hz)", worst, fs);
    }
}

/** Bypass gives the delayed input bit for bit once its fade is over; the engine keeps running, so after
    switching back the output is exactly what it would have been without the bypass. */
void testBypass()
{
    const double fs = 48000.0;
    const Signal in = drumLoop (fs, 2, 1.5, 8.0, 13);
    const Settings s = everythingOn();
    const int latency = latencyAt (fs);
    const int fade = toSamples (fittedTuning().bypassFadeSec, fs);
    const int block = 240, on = 24000, off = 48000;     // block boundaries

    const Signal reference = render (fs, in, s);

    Limiter lim;
    lim.prepare (fs, 2, kMaxBlock);
    Signal x = in;
    for (int pos = 0; pos < length (x); pos += block)
    {
        Settings b = s;
        b.bypass = pos >= on && pos < off;
        processRange (lim, x, pos, pos + block, b, 0);
    }

    bool before = true, bypassed = true, after = true, faded = true;
    for (int c = 0; c < 2; ++c)
    {
        const auto& o = x[static_cast<size_t> (c)];
        const auto& r = reference[static_cast<size_t> (c)];
        const auto& d = in[static_cast<size_t> (c)];
        for (int i = 0; i < on; ++i) before = before && at (o, i) == at (r, i);
        for (int i = on + fade; i < off; ++i) bypassed = bypassed && at (o, i) == at (d, i - latency);
        for (int i = off + fade; i < length (x); ++i) after = after && at (o, i) == at (r, i);
        faded = faded && at (o, on + fade / 2) != at (d, on + fade / 2 - latency);   // a fade, not a switch
    }
    CHECK (before);
    CHECK_MSG (bypassed, "bypass is not the delayed input after its fade");
    CHECK_MSG (after, "output after the bypass differs from uninterrupted processing");
    CHECK (faded);

    // Bypassed from the very start: no fade in.
    const Signal out = render (fs, in, [&] { Settings b = s; b.bypass = true; return b; }(), 5);
    bool exact = true;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < length (out); ++i)
            exact = exact && at (out[static_cast<size_t> (c)], i) == (i < latency ? 0.0f : at (in[static_cast<size_t> (c)], i - latency));
    CHECK_MSG (exact, "bypass from the start is not the delayed input");
}

/** Delta of a transparent setting is silence; with limiting it is what the processing took away. */
void testDelta()
{
    const double fs = 44100.0;
    Signal quiet = noiseSignal (fs, 2, 1.0, 0.1f, 51);
    for (auto& ch : quiet) addSine (ch, 440.0, fs, 0.3f);

    Settings s;
    s.outputDb = -6.0f;
    s.delta = true;
    const Signal out = render (fs, quiet, s, 4);
    const double residue = std::max (testutil::maxAbs (out[0]), testutil::maxAbs (out[1]));
    CHECK_MSG (residue <= 1e-5, "delta of a transparent setting peaks at %.3g", residue);

    // Hot: delta = (output at 0 dB Output) / Gain - delayed input.
    const Signal hot = drumLoop (fs, 2, 1.0, 6.0, 17);
    Settings normal = everythingOn();
    normal.outputDb = 0.0f;
    Settings delta = normal;
    delta.delta = true;
    const Signal y = render (fs, hot, normal);
    const Signal d = render (fs, hot, delta);
    const int latency = latencyAt (fs);
    const float inverse = 1.0f / static_cast<float> (std::pow (10.0, static_cast<double> (normal.gainDb) / 20.0));
    double worst = 0.0;
    for (int c = 0; c < 2; ++c)
        for (int i = latency; i < length (d); ++i)
        {
            const double expected = static_cast<double> (at (y[static_cast<size_t> (c)], i) * inverse) - at (hot[static_cast<size_t> (c)], i - latency);
            worst = std::max (worst, std::abs (at (d[static_cast<size_t> (c)], i) - expected));
        }
    CHECK_MSG (worst <= 1e-5, "delta differs from processed / gain - dry by %.3g", worst);
    CHECK (testutil::maxAbs (d[0]) > 0.01);
}

/** Any split of the input, including calls longer than maxBlockSize, gives bit-identical output. */
void testBlocks()
{
    for (const auto& [fs, numCh] : { std::pair { 48000.0, 2 }, std::pair { 44100.0, 1 } })
    {
        const Signal in = drumLoop (fs, numCh, 1.0, 10.0, 23);
        const Settings s = everythingOn();
        const Signal whole = render (fs, in, s, 0);
        for (const uint32_t seed : { 1u, 2u })
        {
            const Signal split = render (fs, in, s, seed);
            bool same = true;
            for (int c = 0; c < numCh; ++c)
                same = same && testutil::identical (whole[static_cast<size_t> (c)], split[static_cast<size_t> (c)]);
            CHECK_MSG (same, "block split %u changes the output (%.0f Hz, %d ch)", seed, fs, numCh);
        }
    }
}

/** process() does not allocate, even while every setting changes from one call to the next. */
void testNoAllocation()
{
    const double fs = 48000.0;
    Signal x = drumLoop (fs, 2, 1.0, 10.0, 29);
    Limiter lim;
    lim.prepare (fs, 2, kMaxBlock);
    std::mt19937 rng (77);
    long allocations = 0;
    testutil::forRandomBlocks (length (x), kMaxBlock, 8, [&] (int offset, int n)
    {
        Settings s = randomSettings (rng);
        s.bypass = rng() % 5 == 0;
        s.delta = rng() % 5 == 0;
        processRange (lim, x, offset, offset + n, s, 0, &allocations);
    });
    processRange (lim, x, 0, length (x), everythingOn(), 0, &allocations);    // one call, split inside
    CHECK_MSG (allocations == 0, "%ld allocations in process()", allocations);
}

/** Every option at its extreme: silence gives exact silence, states run down to exact zero, and huge,
    infinite or not-a-number input gives finite output within the ceiling. Out-of-range settings are
    clamped. */
void testExtremes()
{
    const double fs = 96000.0;
    Settings s = everythingOn();
    s.gainDb = 20.0f; s.outputDb = 0.0f; s.character = 10.0f; s.style = 3; s.liftDb = 10.0f;
    s.softClipMix = 1.0f; s.softClipShape = 2; s.punch = 2.0f; s.stereoIndTransient = 1.0f; s.stereoIndSustain = 1.0f;

    const Signal silence = render (fs, zeros (2, toSamples (0.5, fs)), s, 6);
    CHECK (testutil::maxAbs (silence[0]) == 0.0 && testutil::maxAbs (silence[1]) == 0.0);

    // Hot noise, then silence: the output runs down to exact zero (DC filter off: its tail is long).
    {
        Settings t = s;
        t.dcFilter = false;
        Signal x = noiseSignal (fs, 2, 2.0, 0.0f, 1);
        const Signal burst = noiseSignal (fs, 2, 0.5, 10.0f, 61);
        for (int c = 0; c < 2; ++c) std::copy (burst[static_cast<size_t> (c)].begin(), burst[static_cast<size_t> (c)].end(), x[static_cast<size_t> (c)].begin());
        const Signal out = render (fs, x, t);
        bool zero = true;
        for (const auto& ch : out)
            for (int i = length (out) - toSamples (0.5, fs); i < length (out); ++i) zero = zero && at (ch, i) == 0.0f;
        CHECK_MSG (zero, "output does not run down to exact zero after the input stops");
    }

    Signal wild = zeros (2, toSamples (0.5, fs));
    for (int i = 0; i < length (wild); ++i)
    {
        const int phase = (i / 1000) % 5;
        const float big = phase == 0 ? 1e30f : (phase == 1 ? std::numeric_limits<float>::max() : (phase == 2 ? 3e5f : 0.0f));
        wild[0][static_cast<size_t> (i)] = (i % 2 == 0 ? big : -big);
        wild[1][static_cast<size_t> (i)] = (i % 3 == 0 ? -big : big);
        if (phase == 3 && i % 50 == 0)
        {
            wild[0][static_cast<size_t> (i)] = std::numeric_limits<float>::infinity();
            wild[1][static_cast<size_t> (i)] = std::numeric_limits<float>::quiet_NaN();
        }
    }

    Settings outOfRange = s;
    outOfRange.gainDb = 1000.0f; outOfRange.outputDb = 50.0f; outOfRange.character = std::numeric_limits<float>::quiet_NaN();
    outOfRange.style = 99; outOfRange.softClipShape = -5; outOfRange.liftDb = 1e9f; outOfRange.punch = -3.0f;

    for (const Settings& t : { s, outOfRange })
    {
        bool metersOk = true;
        const Signal out = render (fs, wild, t, 9, &metersOk);
        bool finite = true;
        for (const auto& ch : out) for (const float v : ch) finite = finite && std::isfinite (v);
        CHECK (finite);
        CHECK (metersOk);
        CHECK (std::max (testutil::maxAbs (out[0]), testutil::maxAbs (out[1])) <= 1.0);
    }

    // Delta with huge but finite input stays finite.
    Settings d = s;
    d.delta = true;
    Signal huge = noiseSignal (fs, 2, 0.3, 1e30f, 71);
    const Signal out = render (fs, huge, d, 10);
    bool finite = true;
    for (const auto& ch : out) for (const float v : ch) finite = finite && std::isfinite (v);
    CHECK (finite);
}

/** Real-time factor, stereo, every option on: the best of three passes, so that a busy machine does not
    decide the result. Then the worst single call at 192 kHz in 128-sample blocks, as a share of the
    block's duration, each block timed as the best of three identical runs: work that bunches up in
    one call (the selector used to do a whole hop of transforms at once) makes a host drop out even
    when the average is low. Only an optimised build is held to the 10x minimum and the 0.5 peak. */
void testCpu()
{
    using Clock = std::chrono::steady_clock;
    double factor[2] = {};
    const double rates[2] = { 48000.0, 192000.0 };
    for (int k = 0; k < 2; ++k)
    {
        const double seconds = k == 0 ? 2.0 : 0.5;
        const Signal in = drumLoop (rates[k], 2, seconds, 10.0, 3);
        Limiter lim;
        lim.prepare (rates[k], 2, kMaxBlock);
        for (int pass = 0; pass < 3; ++pass)
        {
            Signal x = in;
            const auto start = Clock::now();
            for (int pos = 0; pos < length (x); pos += kMaxBlock)
                processRange (lim, x, pos, std::min (length (x), pos + kMaxBlock), everythingOn(), 0);
            factor[k] = std::max (factor[k], seconds / std::chrono::duration<double> (Clock::now() - start).count());
        }
    }

    const double fs = 192000.0;
    const int block = 128;
    const Signal in = noiseSignal (fs, 2, 1.0, 3.0f, 81);
    const int blocks = length (in) / block;
    std::vector<double> best (static_cast<size_t> (blocks), 1.0e9);
    for (int pass = 0; pass < 3; ++pass)
    {
        Limiter lim;
        lim.prepare (fs, 2, block);
        Signal x = in;
        for (int b = 0; b < blocks; ++b)
        {
            float* io[2] = { x[0].data() + b * block, x[1].data() + b * block };
            const auto start = Clock::now();
            lim.process (io, block, everythingOn());
            best[static_cast<size_t> (b)] = std::min (best[static_cast<size_t> (b)], std::chrono::duration<double> (Clock::now() - start).count());
        }
    }
    const double peakLoad = *std::max_element (best.begin(), best.end()) * fs / block;

    std::printf ("timing: stereo, every option on: %.1fx real time at 48 kHz, %.1fx at 192 kHz; worst 128-sample call at 192 kHz %.2f of real time\n",
                 factor[0], factor[1], peakLoad);
#ifdef NDEBUG
    // Shared CI machines time too noisily for a hard limit; they set LUFSMAXX_SKIP_TIMING and only print.
    if (std::getenv ("LUFSMAXX_SKIP_TIMING") == nullptr)
    {
        CHECK_MSG (factor[0] >= 10.0, "only %.1fx real time at 48 kHz", factor[0]);
        CHECK_MSG (peakLoad < 0.5, "a 128-sample call at 192 kHz takes %.2f of real time", peakLoad);
    }
#endif
}

} // namespace

int main()
{
    testLatency();
    testFittedTuning();
    testTransparency();
    testCeiling();
    testTruePeak();
    testCatchIdle();
    testPunch();
    testPunchDrive();
    testDcSwitch();
    testBypass();
    testDelta();
    testBlocks();
    testNoAllocation();
    testExtremes();
    testCpu();
    return testutil::finish ("test_engine");
}
