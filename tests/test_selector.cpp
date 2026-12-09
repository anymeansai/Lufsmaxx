// Tests for SpeedSelector (docs/DESIGN.md, "SpeedSelector").
//
// Frame sizes, bank latencies and the selector latency are worked out by hand from the default
// tunings. The audibility tests compare materials with each other (a tone against noise, one
// Character against another), not against stored outputs of the module.

#include "TestUtil.h"

#include "lufsmaxx/SpeedSelector.h"

#include <algorithm>
#include <chrono>
#include <limits>

using namespace lufsmaxx;

namespace {

constexpr int kMaxBlock = 512;
constexpr int kTop = 7;                 // K-1 of the default family (8 candidates)

/** Sample rates under test. The analysis runs at fb = fs / R (R = 1, 2, 4 for <= 50, <= 100, above
    100 kHz): frame = nextPow2 (round (0.04 * fb)), bankLatency = 2 * round (0.004 * fb), both in
    base-rate samples. decimDelay = (taps - 1) / 2 of the decimation filter, taps = Kaiser's estimate
    for 60 dB over a transition of 2 * (fb/2 - 20 kHz), made odd: 45 taps at 96 kHz, 89 at 192 kHz. */
struct Rate { double fs; int frame; int bankLatency; int factor; int decimDelay; };
constexpr Rate kRates[] = { { 44100.0, 2048, 352, 1, 0 }, { 48000.0, 2048, 384, 1, 0 },
                            { 96000.0, 2048, 384, 2, 22 }, { 192000.0, 2048, 384, 4, 44 } };

using Signal = std::vector<std::vector<float>>;     // [channel][sample]

int toSamples (double seconds, double fs) { return static_cast<int> (std::lround (seconds * fs)); }
int length (const Signal& x) { return static_cast<int> (x[0].size()); }

/** Full-rate hop R * N/4 and latency R (Le + N/2 + 2H) + D, by hand from the table. The second H is
    the hop over which a frame's transforms are spread before its decision is taken. */
int hopOf (const Rate& r) { return r.factor * r.frame / 4; }
int latencyOf (const Rate& r) { return r.factor * (r.bankLatency + r.frame / 2 + 2 * (r.frame / 4)) + r.decimDelay; }

Signal sineSignal (double fs, int numCh, double seconds, double freq, float amp)
{
    Signal x;
    for (int c = 0; c < numCh; ++c)
        x.push_back (testutil::sine (toSamples (seconds, fs), freq, fs, amp, 0.3 * c));
    return x;
}

Signal noiseSignal (double fs, int numCh, double seconds, float amp, uint32_t seed)
{
    Signal x;
    for (int c = 0; c < numCh; ++c)
        x.push_back (testutil::noise (toSamples (seconds, fs), seed + static_cast<uint32_t> (c), amp));
    return x;
}

/** A tone with noise on top: peaks reach 2 (6 dB over), audibility somewhere between the two. */
Signal mixSignal (double fs, int numCh, double seconds)
{
    Signal x = sineSignal (fs, numCh, seconds, 100.0, 1.2f);
    const Signal n = noiseSignal (fs, numCh, seconds, 0.8f, 11);
    for (int c = 0; c < numCh; ++c)
        for (size_t i = 0; i < x[0].size(); ++i)
            x[static_cast<size_t> (c)][i] += n[static_cast<size_t> (c)][i];
    return x;
}

/** Programme-like material: 0.1 s sections of tones and noise at levels from well under to well
    over the ceiling, with some silent sections. */
Signal programme (double fs, int numCh, double seconds, uint32_t seed)
{
    const int total = toSamples (seconds, fs);
    const int section = toSamples (0.1, fs);
    const Signal low = sineSignal (fs, numCh, seconds, 110.0, 0.6f);
    const Signal high = sineSignal (fs, numCh, seconds, 1700.0, 0.3f);
    const Signal hiss = noiseSignal (fs, numCh, seconds, 0.4f, seed);

    std::mt19937 rng (seed);
    Signal x (static_cast<size_t> (numCh), std::vector<float> (static_cast<size_t> (total), 0.0f));

    for (int start = 0; start < total; start += section)
    {
        const auto pick = rng() % 6;
        const float level = pick == 0 ? 0.0f : 0.5f * static_cast<float> (pick);     // 0, 0.5 .. 2.5

        for (int c = 0; c < numCh; ++c)
            for (int i = start; i < std::min (total, start + section); ++i)
            {
                const auto ci = static_cast<size_t> (c);
                const auto ii = static_cast<size_t> (i);
                x[ci][ii] = level * (low[ci][ii] + high[ci][ii] + hiss[ci][ii]);
            }
    }

    return x;
}

/** Runs x[begin, end) through the selector: one call for the whole range when blockSeed is 0
    (more than maxBlockSize samples, so the selector has to split it), else random blocks. */
void processRange (SpeedSelector& sel, const Signal& x, std::vector<float>& out, int begin, int end, uint32_t blockSeed,
                   long* allocations = nullptr)
{
    const auto call = [&] (int offset, int n)
    {
        const float* ptr[2] = { x.front().data() + offset, x.back().data() + offset };
        testutil::AllocGuard guard;
        sel.process (ptr, n, out.data() + offset);
        if (allocations != nullptr) *allocations += guard.count();
    };

    if (blockSeed == 0)
        call (begin, end - begin);
    else
        testutil::forRandomBlocks (end - begin, kMaxBlock, blockSeed, [&] (int offset, int n) { call (begin + offset, n); });
}

std::vector<float> run (const Rate& r, const Signal& x, float character, int style,
                        const SelectorTuning& tuning = SelectorTuning {}, bool linked = true)
{
    SpeedSelector sel;
    sel.prepare (r.fs, static_cast<int> (x.size()), kMaxBlock, SpeedFamilyTuning {}, tuning, PsychoTuning {});
    sel.setControls (character, style, linked);

    std::vector<float> out (x[0].size(), -1.0f);
    processRange (sel, x, out, 0, length (x), 0);
    return out;
}

/** Mean index over [from, to) seconds. */
double meanIndex (const std::vector<float>& out, double fs, double from, double to)
{
    double sum = 0.0;
    const int a = toSamples (from, fs), b = toSamples (to, fs);
    for (int i = a; i < b; ++i)
        sum += out[static_cast<size_t> (i)];
    return sum / (b - a);
}

/** A step in the decision reaches the output where latency() says, counted from the centre of the
    frame that made it. Tuned so that every decision is K-1 under style Open and 0 under Hard. */
void testLatency (const Rate& r, int numCh)
{
    SelectorTuning t;
    t.toleranceDbAtZero = -1.0e9f;          // nothing is ever clean enough ...
    t.toleranceDbPerUnit = 0.0f;
    t.slowPenaltyDbPerStep = -1.0e6f;       // ... and the slowest always scores best
    t.capBase[3] = 0.0f;                    // Hard: cap 0, nothing above it
    t.capPerCharacter[3] = 0.0f;
    t.capSlope = 0.0f;

    SpeedSelector sel;
    sel.prepare (r.fs, numCh, kMaxBlock, SpeedFamilyTuning {}, t, PsychoTuning {});
    CHECK_MSG (sel.latency() == latencyOf (r), "fs %.0f: latency %d, expected %d", r.fs, sel.latency(), latencyOf (r));

    const Signal x = noiseSignal (r.fs, numCh, 1.0, 2.0f, 5);
    const int total = length (x);
    const int hop = hopOf (r);
    const int switchAt = toSamples (0.5, r.fs) + 37;

    std::vector<float> out (static_cast<size_t> (total), -1.0f);
    sel.setControls (0.0f, 0, true);
    processRange (sel, x, out, 0, switchAt, 3);
    sel.setControls (0.0f, 3, true);
    processRange (sel, x, out, switchAt, total, 4);

    // The first decision after the switch is taken after sample n0 - 1 and held from n0. It is the
    // decision of the frame that ended one hop earlier, whose centre is base sample
    // (n0 - hop) / R - N/2 - Le, which the decimation filter centred D samples earlier still.
    const int n0 = (switchAt / hop + 1) * hop;
    const int centre = n0 - hop - r.factor * (r.frame / 2 + r.bankLatency) - r.decimDelay;
    const int at = centre + latencyOf (r);
    const float mid = 0.5f * kTop;

    // The first decision is taken at the second boundary and has fully passed the smoother 2 hops on.
    bool before = true, after = true;
    for (int i = 4 * hop; i < n0; ++i) before = before && out[static_cast<size_t> (i)] == static_cast<float> (kTop);
    for (int i = n0 + 2 * hop; i < total; ++i) after = after && out[static_cast<size_t> (i)] == 0.0f;

    CHECK (before);
    CHECK (after);
    CHECK_MSG (out[static_cast<size_t> (at - 1)] > mid && out[static_cast<size_t> (at)] < mid,
               "fs %.0f: index %.4f, %.4f around sample %d", r.fs, static_cast<double> (out[static_cast<size_t> (at - 1)]),
               static_cast<double> (out[static_cast<size_t> (at)]), at);
}

/** Random block sizes and a call far larger than maxBlockSize give bit-identical output, also across
    a change of controls and after reset(); no allocation in process(); the index stays finite and in
    [lowest floor, K-1], including for huge and zero input. With floorMix > 0 the floor follows the
    tonality of the programme, which changes from section to section. */
void testBlocksAndBounds (const Rate& r, int numCh, bool linked, float floorMix)
{
    SelectorTuning t;
    t.indexFloor = 0.5f;
    t.floorTonalityMix = floorMix;
    t.sustainLift = floorMix > 0.0f ? 2.0f : 0.0f;     // with the tonal floor, the sustain lift too
    t.sustainRiseSec = 0.05f;
    t.sustainFallSec = 0.2f;
    const float lowest = t.indexFloor * (1.0f - floorMix);

    Signal x = programme (r.fs, numCh, 2.0, 21);
    const int total = length (x);
    const int switchAt = toSamples (0.9, r.fs) + 101;

    // Extremes at the end: huge values, the largest float, then silence.
    for (auto& ch : x)
        for (int i = toSamples (1.5, r.fs); i < toSamples (1.8, r.fs); ++i)
            ch[static_cast<size_t> (i)] = i < toSamples (1.65, r.fs) ? 1.0e30f * ch[static_cast<size_t> (i - toSamples (1.0, r.fs))]
                                        : (i % 3 == 0 ? std::numeric_limits<float>::max() : (i % 3 == 1 ? -std::numeric_limits<float>::max() : 0.0f));
    for (auto& ch : x)
        std::fill (ch.begin() + toSamples (1.8, r.fs), ch.end(), 0.0f);

    SpeedSelector sel;
    sel.prepare (r.fs, numCh, kMaxBlock, SpeedFamilyTuning {}, t, PsychoTuning {});

    const auto pass = [&] (uint32_t seedA, uint32_t seedB, long* allocations)
    {
        std::vector<float> out (static_cast<size_t> (total), -1.0f);
        sel.reset();
        sel.setControls (3.0f, 1, linked);
        processRange (sel, x, out, 0, switchAt, seedA, allocations);
        sel.setControls (8.0f, 2, linked);
        processRange (sel, x, out, switchAt, total, seedB, allocations);
        return out;
    };

    long allocations = 0;
    const std::vector<float> whole = pass (0, 0, nullptr);
    const std::vector<float> blocks = pass (7, 8, &allocations);
    const std::vector<float> again = pass (0, 0, nullptr);

    CHECK_MSG (testutil::identical (whole, blocks), "fs %.0f, %d ch, linked %d, floor mix %.1f", r.fs, numCh,
               static_cast<int> (linked), static_cast<double> (floorMix));
    CHECK (testutil::identical (whole, again));
    CHECK (allocations == 0);

    bool inRange = true;
    for (float v : whole) inRange = inRange && std::isfinite (v) && v >= lowest && v <= static_cast<float> (kTop);
    CHECK (inRange);

    // The index must actually have moved, or the checks above prove little.
    CHECK (*std::max_element (whole.begin(), whole.end()) > 2.0f);
}

/** With nothing over the ceiling no decision is ever taken: the index stays exactly at the floor. */
void testNoLimiting (const Rate& r, int numCh)
{
    Signal x = programme (r.fs, numCh, 1.0, 31);
    for (auto& ch : x)
        for (auto& v : ch) v *= 0.99f / 2.6f;     // the loudest section peaks just under 1

    for (float floor : { 0.0f, 1.5f })
    {
        SelectorTuning t;
        t.indexFloor = floor;
        const std::vector<float> out = run (r, x, 10.0f, 0, t);

        bool constant = true;
        for (float v : out) constant = constant && v == floor;
        CHECK_MSG (constant, "fs %.0f, %d ch, floor %.1f", r.fs, numCh, static_cast<double> (floor));
    }
}

/** The same 6 dB overshoot on a 100 Hz tone and on white noise: distortion of the tone is far
    more audible, so it settles on a clearly slower index. */
void testToneVersusNoise (const Rate& r, int numCh)
{
    const std::vector<float> tone = run (r, sineSignal (r.fs, numCh, 1.5, 100.0, 2.0f), 2.0f, 1);
    const std::vector<float> noise = run (r, noiseSignal (r.fs, numCh, 1.5, 2.0f, 41), 2.0f, 1);

    const double toneIndex = meanIndex (tone, r.fs, 1.0, 1.5);
    const double noiseIndex = meanIndex (noise, r.fs, 1.0, 1.5);
    CHECK_MSG (toneIndex > noiseIndex + 2.0, "fs %.0f, %d ch: tone %.2f, noise %.2f", r.fs, numCh, toneIndex, noiseIndex);
}

/** Tonal floor, with a tolerance so high that every candidate is clean enough: without a floor every
    decision would be 0, so the index shows the floor in force. A 1 kHz tone and white noise, both 6 dB
    over. Mix 0 is the constant floor on both, and the other floor settings change nothing, bit for
    bit. Mix 1 keeps the tone at the floor and lets the noise go far below it; mix 0.5 puts the
    noise at half the floor. */
void testTonalFloor (const Rate& r, int numCh)
{
    SelectorTuning t;
    t.toleranceDbAtZero = 200.0f;
    t.indexFloor = 2.0f;

    const Signal tone = sineSignal (r.fs, numCh, 1.5, 1000.0, 2.0f);
    const Signal noise = noiseSignal (r.fs, numCh, 1.5, 2.0f, 41);
    const auto settled = [&] (const std::vector<float>& out, bool lowest)
    {
        const auto a = out.begin() + toSamples (1.0, r.fs), b = out.begin() + toSamples (1.5, r.fs);
        return static_cast<double> (lowest ? *std::min_element (a, b) : *std::max_element (a, b));
    };

    SelectorTuning other = t;
    other.floorLowHz = 300.0f;
    other.floorHighHz = 3000.0f;
    other.floorNoiseFlatnessDb = -10.0f;
    other.floorToneFlatnessDb = -12.0f;
    other.floorSmoothSec = 0.01f;
    other.floorTonalityExponent = 3.0f;

    for (const Signal* x : { &tone, &noise })
    {
        const std::vector<float> constant = run (r, *x, 2.0f, 1, t);
        CHECK (testutil::identical (constant, run (r, *x, 2.0f, 1, other)));
        CHECK_MSG (settled (constant, true) == 2.0 && settled (constant, false) == 2.0, "fs %.0f, %d ch", r.fs, numCh);
    }

    t.floorTonalityMix = 1.0f;
    const double toneLow = settled (run (r, tone, 2.0f, 1, t), true);
    const double noiseHigh = settled (run (r, noise, 2.0f, 1, t), false);
    CHECK_MSG (toneLow >= 2.0 - 1.0e-4 && noiseHigh < 0.2, "fs %.0f, %d ch: tone min %.4f, noise max %.4f", r.fs, numCh,
               toneLow, noiseHigh);

    t.floorTonalityMix = 0.5f;
    const std::vector<float> half = run (r, noise, 2.0f, 1, t);
    CHECK_MSG (settled (half, true) >= 1.0 && settled (half, false) < 1.1, "fs %.0f, %d ch: noise %.4f .. %.4f", r.fs, numCh,
               settled (half, true), settled (half, false));
}

/** Higher Character never gives a lower index on the same material (0, 5, 10). */
void testCharacter (const Rate& r, int numCh)
{
    const Signal x = mixSignal (r.fs, numCh, 1.5);
    const std::vector<float> c0 = run (r, x, 0.0f, 1);
    const std::vector<float> c5 = run (r, x, 5.0f, 1);
    const std::vector<float> c10 = run (r, x, 10.0f, 1);

    const double m0 = meanIndex (c0, r.fs, 1.0, 1.5);
    const double m5 = meanIndex (c5, r.fs, 1.0, 1.5);
    const double m10 = meanIndex (c10, r.fs, 1.0, 1.5);
    CHECK_MSG (m0 <= m5 && m5 <= m10 && m10 > m0 + 0.5, "fs %.0f, %d ch: %.2f, %.2f, %.2f", r.fs, numCh, m0, m5, m10);

    // Per sample too: the scores do not depend on the controls, so the decisions are ordered frame
    // by frame. The tolerance only allows for the smoother's rounding.
    bool ordered = true;
    for (size_t i = 0; i < c0.size(); ++i)
        ordered = ordered && c5[i] >= c0[i] - 1.0e-5f && c10[i] >= c5[i] - 1.0e-5f;
    CHECK (ordered);
}

/** Sustain lift, with a tolerance so high that every candidate is clean enough, so the index shows
    the floor plus the lift. Tonal floor mix 1, floor 1, lift 3 at Character 10, curve 2, rise 0.25 s, fall 0.05 s.
      - A lift of 0 is the plain floor, bit for bit, whatever the lift's other settings.
      - A 1 kHz tone 6 dB over settles at 1 + 3 (c / 10)^2, at Character 10 and 5; white noise gets none.
      - The lift grows while limiting goes on: lower 0.1 s into the tone than at its end.
      - After a pause it starts again from where its follower fell to.
      - Style Hard compresses the lift above its cap, but never takes the index below the floor. */
void testSustainLift (const Rate& r, int numCh)
{
    SelectorTuning t;
    t.toleranceDbAtZero = 200.0f;
    t.indexFloor = 1.0f;
    t.floorTonalityMix = 1.0f;

    const Signal tone = sineSignal (r.fs, numCh, 1.5, 1000.0, 2.0f);
    const Signal noise = noiseSignal (r.fs, numCh, 1.5, 2.0f, 51);
    const auto at = [&] (const std::vector<float>& out, double seconds) { return static_cast<double> (out[static_cast<size_t> (toSamples (seconds, r.fs))]); };

    SelectorTuning other = t;
    other.sustainLiftCurve = 3.0f;
    other.sustainRiseSec = 0.01f;
    other.sustainFallSec = 0.0f;
    const std::vector<float> plain = run (r, tone, 10.0f, 0, t);
    CHECK (testutil::identical (plain, run (r, tone, 10.0f, 0, other)));

    t.sustainLift = 3.0f;
    t.sustainLiftCurve = 2.0f;
    t.sustainRiseSec = 0.25f;
    t.sustainFallSec = 0.05f;

    const std::vector<float> c10 = run (r, tone, 10.0f, 0, t);
    const std::vector<float> c5 = run (r, tone, 5.0f, 0, t);
    const std::vector<float> n10 = run (r, noise, 10.0f, 0, t);
    const double noiseMax = *std::max_element (n10.begin() + toSamples (1.0, r.fs), n10.end());
    CHECK_MSG (std::abs (at (c10, 1.45) - 4.0) < 0.02 && std::abs (at (c5, 1.45) - 1.75) < 0.02 && noiseMax < 0.2,
               "fs %.0f, %d ch: tone %.4f (c10), %.4f (c5), noise max %.4f", r.fs, numCh, at (c10, 1.45), at (c5, 1.45), noiseMax);
    CHECK_MSG (at (c10, 0.2) < at (c10, 1.45) - 0.5, "fs %.0f, %d ch: %.4f at 0.2 s, %.4f at 1.45 s", r.fs, numCh,
               at (c10, 0.2), at (c10, 1.45));

    // Tone, 0.4 s of silence, tone again: the follower falls with 0.05 s, so the second tone starts
    // from far less lift than the first one ended with.
    Signal gap = tone;
    for (auto& ch : gap)
        std::fill (ch.begin() + toSamples (0.7, r.fs), ch.begin() + toSamples (1.1, r.fs), 0.0f);
    const std::vector<float> resumed = run (r, gap, 10.0f, 0, t);
    CHECK_MSG (at (resumed, 0.65) > 3.0 && at (resumed, 1.15) < at (resumed, 0.65) - 1.0,
               "fs %.0f, %d ch: %.4f before the pause, %.4f after", r.fs, numCh, at (resumed, 0.65), at (resumed, 1.15));

    // Style Hard at Character 10: cap = 7 * (0.15 + 0.2) = 2.45, so 1 + 3 lands at 2.45 + 0.5 * 1.55.
    const double hard = at (run (r, tone, 10.0f, 3, t), 1.45);
    CHECK_MSG (std::abs (hard - 3.225) < 0.02, "fs %.0f, %d ch: hard %.4f", r.fs, numCh, hard);
    t.indexFloor = 3.0f;
    t.sustainLift = 0.0f;
    const double floorOnly = at (run (r, tone, 10.0f, 3, t), 1.45);
    CHECK_MSG (std::abs (floorOnly - 3.0) < 1.0e-5, "fs %.0f, %d ch: floor under Hard %.6f", r.fs, numCh, floorOnly);
}

/** Style Hard at Character 0 keeps the index at or below cap + capSlope * (K-1 - cap), on material
    that goes above it under style Open. */
void testStyleCap (const Rate& r, int numCh)
{
    const SelectorTuning t;
    const double cap = kTop * (t.capBase[3] + t.capPerCharacter[3] * 0.0);
    const double bound = cap + t.capSlope * (kTop - cap);

    const Signal x = sineSignal (r.fs, numCh, 1.5, 100.0, 2.0f);
    const std::vector<float> hard = run (r, x, 0.0f, 3);
    const std::vector<float> open = run (r, x, 0.0f, 0);

    const double hardMax = *std::max_element (hard.begin(), hard.end());
    const double openMax = *std::max_element (open.begin(), open.end());
    CHECK_MSG (hardMax <= bound + 1.0e-5, "fs %.0f, %d ch: max %.4f, bound %.4f", r.fs, numCh, hardMax, bound);
    CHECK_MSG (openMax > bound, "fs %.0f, %d ch: open max %.4f", r.fs, numCh, openMax);
}

/** One line: cost per second of stereo audio at 48 kHz, limiting all the time. */
void printTiming()
{
    const Rate& r = kRates[1];
    const Signal x = mixSignal (r.fs, 2, 10.0);
    SpeedSelector sel;
    sel.prepare (r.fs, 2, kMaxBlock, SpeedFamilyTuning {}, SelectorTuning {}, PsychoTuning {});

    std::vector<float> out (x[0].size());
    const auto start = std::chrono::steady_clock::now();
    for (int offset = 0; offset < length (x); offset += kMaxBlock)
    {
        const float* ptr[2] = { x[0].data() + offset, x[1].data() + offset };
        sel.process (ptr, std::min (kMaxBlock, length (x) - offset), out.data() + offset);
    }
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();

    std::printf ("timing: stereo 48 kHz, limiting throughout, %.0f us per second of audio, %.0fx real time\n",
                 1.0e6 * seconds / 10.0, 10.0 / seconds);
}

} // namespace

int main()
{
    for (const Rate& r : kRates)
        for (int numCh : { 1, 2 })
        {
            testLatency (r, numCh);
            testBlocksAndBounds (r, numCh, true, 0.0f);
            testBlocksAndBounds (r, numCh, true, 1.0f);
            if (numCh == 2)
                for (float mix : { 0.0f, 1.0f })
                    testBlocksAndBounds (r, numCh, false, mix);
            testNoLimiting (r, numCh);
            testToneVersusNoise (r, numCh);
            testTonalFloor (r, numCh);
            testCharacter (r, numCh);
            testSustainLift (r, numCh);
            testStyleCap (r, numCh);
        }

    printTiming();
    return testutil::finish ("test_selector");
}
