// Tests for the time-domain primitives: SlidingMax, HannSmoother and DelayLine.
//
// Every expectation comes from a hand-worked example, a closed form or a slow reference written in
// this file. The implementation's own output is only compared with itself where that is the property
// under test (block-size invariance, push() against process(), odd symmetry).

#include "TestUtil.h"

#include "lufsmaxx/util/DelayLine.h"
#include "lufsmaxx/util/HannSmoother.h"
#include "lufsmaxx/util/SlidingMax.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <numeric>

using namespace lufsmaxx;
using testutil::AllocGuard;

namespace {

// The direct convolution costs L operations per sample. Optimised builds check every sample of the
// long run; unoptimised and sanitizer builds check an evenly spread subset so they finish in reasonable time.
#if defined (NDEBUG) && ! defined (__SANITIZE_ADDRESS__)
constexpr bool kFullReference = true;
#else
constexpr bool kFullReference = false;
#endif

constexpr double kTwoPi = 6.283185307179586476925286766559;

int isize (const std::vector<float>& v) { return static_cast<int> (v.size()); }

uint32_t bitsOf (float v)
{
    uint32_t u = 0;
    std::memcpy (&u, &v, sizeof u);
    return u;
}

float floatFromBits (uint32_t u)
{
    float v = 0.0f;
    std::memcpy (&v, &u, sizeof v);
    return v;
}

/** Stricter than testutil::identical: tells +0 from -0 and compares NaN payloads. */
bool sameBits (const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size()
        && (a.empty() || std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) == 0);
}

bool allFinite (const std::vector<float>& x)
{
    for (float v : x)
        if (! std::isfinite (v)) return false;
    return true;
}

//======================================================================================================
// Ways of running a module over a buffer

template <class Module>
std::vector<float> runProcess (Module& m, const std::vector<float>& x)
{
    std::vector<float> y (x.size());
    m.process (x.data(), y.data(), isize (x));
    return y;
}

template <class Module>
std::vector<float> runPush (Module& m, const std::vector<float>& x)
{
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i)
        y[i] = m.push (x[i]);
    return y;
}

/** In place, in pseudo-random block sizes. Adds the allocations made inside process() to *allocs. */
template <class Module>
std::vector<float> runBlocksInPlace (Module& m, const std::vector<float>& x, int maxBlock, uint32_t seed, long* allocs = nullptr)
{
    std::vector<float> y = x;
    long count = 0;
    testutil::forRandomBlocks (isize (x), maxBlock, seed, [&] (int offset, int n)
    {
        AllocGuard guard;
        m.process (y.data() + offset, y.data() + offset, n);
        count += guard.count();
    });
    if (allocs != nullptr)
        *allocs += count;
    return y;
}

/** One block, sample by sample and random blocks in place must agree to the bit, without allocating. */
template <class Module, class Reset>
void checkStreaming (Module& m, Reset&& reset, const std::vector<float>& x, const char* what, int length)
{
    reset();
    const auto whole = runProcess (m, x);

    reset();
    const auto single = runPush (m, x);
    CHECK_MSG (sameBits (whole, single), "%s L=%d: push() and process() differ", what, length);

    long allocs = 0;
    for (int maxBlock : { 1, 5, 64, 1024 })
        for (uint32_t seed : { 3u, 77u })
        {
            reset();
            const auto blocks = runBlocksInPlace (m, x, maxBlock, seed + static_cast<uint32_t> (maxBlock), &allocs);
            CHECK_MSG (sameBits (whole, blocks), "%s L=%d: output depends on block size (max block %d, seed %u)", what, length, maxBlock, seed);
        }
    CHECK_MSG (allocs == 0, "%s L=%d: %ld allocations in process()", what, length, allocs);
}

//======================================================================================================
// Test signals

/** Noise whose level and offset switch every few thousand samples, with silences in between. */
std::vector<float> programme (int n, uint32_t seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    std::vector<float> x (static_cast<size_t> (n));
    float level = 1.0f, offset = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        if (i % 3001 == 0)
        {
            switch (rng() % 6u)
            {
                case 0:  level = 0.0f;    offset = 0.0f;   break;
                case 1:  level = 1.0f;    offset = 0.5f;   break;
                case 2:  level = 1.0e-3f; offset = 0.0f;   break;
                case 3:  level = 0.25f;   offset = -0.25f; break;
                default: level = 0.05f + 0.95f * std::abs (uni (rng)); offset = 0.0f; break;
            }
        }
        x[static_cast<size_t> (i)] = level * uni (rng) + offset;
    }
    return x;
}

/** Long falling runs with jumps to random heights: fills the SlidingMax queue, then empties part of it. */
std::vector<float> decayWithJumps (int n, uint32_t seed, uint32_t jumpEvery, float shift)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> uni (0.0f, 2.0f);
    std::vector<float> x (static_cast<size_t> (n));
    float v = 1.0f;
    for (auto& s : x)
    {
        if (rng() % jumpEvery == 0)
            v = uni (rng);
        else
            v *= 0.9995f;
        s = v + shift;
    }
    return x;
}

/** Limiter-like demand in dB: zero most of the time, dense bursts, a few tall single peaks. Never negative. */
std::vector<float> demand (int n, uint32_t seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> uni (0.0f, 1.0f);
    std::vector<float> x (static_cast<size_t> (n), 0.0f);
    bool burst = false;
    for (auto& s : x)
    {
        if (rng() % 700u == 0)
            burst = ! burst;
        if (burst && rng() % 3u != 0)
            s = 6.0f * uni (rng);
        if (rng() % 900u == 0)
            s = 30.0f * uni (rng);
    }
    return x;
}

/** Non-negative and sparse: exact zeros, huge spikes and tiny values, the worst mix for a running sum. */
std::vector<float> sparseSpikes (int n, uint32_t seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> uni (0.0f, 1.0f);
    std::vector<float> x (static_cast<size_t> (n), 0.0f);
    for (auto& s : x)
    {
        const auto r = rng() % 400u;
        if (r == 0)
            s = 1.0e6f * uni (rng);
        else if (r < 4)
            s = 1.0e-6f * uni (rng);
    }
    return x;
}

//======================================================================================================
// Slow references

/** Maximum over the last `length` samples by looking at every one of them. Samples before the start are `fill`. */
std::vector<float> refSlidingMax (const std::vector<float>& x, int length, float fill)
{
    const int n = isize (x);
    const float* in = x.data();
    std::vector<float> y (x.size());
    float* out = y.data();
    for (int i = 0; i < n; ++i)
    {
        float best = in[i];
        for (int k = 1; k < length; ++k)
        {
            const float v = i - k >= 0 ? in[i - k] : fill;
            if (v > best)
                best = v;
        }
        out[i] = best;
    }
    return y;
}

/** The Hann weights by their closed form. A single weight is the identity. */
std::vector<double> hannWeights (int length)
{
    std::vector<double> w (static_cast<size_t> (length), 1.0);
    if (length > 1)
        for (int m = 0; m < length; ++m)
            w[static_cast<size_t> (m)] = (1.0 - std::cos (kTwoPi * (m + 0.5) / length)) / length;
    return w;
}

/** sum_m w[m] * x[n-m] with all L terms. `newest` points at x[n]; L-1 valid samples must lie before it. */
double directHannAt (const float* newest, const double* w, int length)
{
    double a0 = 0.0, a1 = 0.0, a2 = 0.0, a3 = 0.0;     // four partial sums so the reference is not painfully slow
    int m = 0;
    for (; m + 3 < length; m += 4)
    {
        a0 += w[m] * newest[-m];
        a1 += w[m + 1] * newest[-(m + 1)];
        a2 += w[m + 2] * newest[-(m + 2)];
        a3 += w[m + 3] * newest[-(m + 3)];
    }
    for (; m < length; ++m)
        a0 += w[m] * newest[-m];
    return (a0 + a1) + (a2 + a3);
}

/** Direct Hann convolution of the whole buffer. Samples before the start are `fill`. */
std::vector<double> refHann (const std::vector<float>& x, int length, float fill)
{
    const auto w = hannWeights (length);
    std::vector<float> padded (static_cast<size_t> (length - 1), fill);
    padded.insert (padded.end(), x.begin(), x.end());
    std::vector<double> y (x.size());
    for (int n = 0; n < isize (x); ++n)
        y[static_cast<size_t> (n)] = directHannAt (padded.data() + (length - 1) + n, w.data(), length);
    return y;
}

double maxError (const std::vector<float>& got, const std::vector<double>& expected, int from = 0)
{
    double worst = 0.0;
    for (size_t i = static_cast<size_t> (from); i < got.size(); ++i)
    {
        const double e = std::abs (static_cast<double> (got[i]) - expected[i]);
        if (! (e <= worst))     // also catches NaN
            worst = std::isnan (e) ? std::numeric_limits<double>::infinity() : e;
    }
    return worst;
}

//======================================================================================================
// The allocation guard itself

void testAllocGuardSeesAllocations()
{
    // If the guard were blind, every "no allocation" check below would pass for the wrong reason.
    SlidingMax m;
    HannSmoother s;
    DelayLine d;
    AllocGuard guard;
    m.prepare (1000);
    CHECK (guard.count() >= 1);
    const long afterMax = guard.count();
    s.prepare (1001);
    CHECK (guard.count() > afterMax);
    const long afterHann = guard.count();
    d.prepare (1000);
    CHECK (guard.count() > afterHann);
}

//======================================================================================================
// SlidingMax

void testSlidingMaxHandWorked()
{
    {
        // L = 5, missing history counts as 3.
        SlidingMax m;
        m.prepare (5);
        m.reset (3.0f);
        CHECK (m.length() == 5);
        const float in[]       = { 1.0f, 2.0f, 7.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.5f };
        const float expected[] = { 3.0f, 3.0f, 7.0f, 7.0f, 7.0f, 7.0f, 7.0f, 1.0f, 1.0f };
        for (int i = 0; i < 9; ++i)
        {
            const float y = m.push (in[i]);
            CHECK_MSG (y == expected[i], "step %d: got %g, expected %g", i, static_cast<double> (y), static_cast<double> (expected[i]));
        }
    }
    {
        // prepare() resets with fill 0, which wins over negative input until it has left the window.
        SlidingMax m;
        m.prepare (3);
        const float in[]       = { -1.0f, -2.0f, -3.0f, -4.0f, -0.5f, -9.0f, -9.0f, -9.0f };
        const float expected[] = {  0.0f,  0.0f, -1.0f, -2.0f, -0.5f, -0.5f, -0.5f, -9.0f };
        for (int i = 0; i < 8; ++i)
        {
            const float y = m.push (in[i]);
            CHECK_MSG (y == expected[i], "step %d: got %g, expected %g", i, static_cast<double> (y), static_cast<double> (expected[i]));
        }
    }
    {
        // The lowest float as fill means "no history at all".
        SlidingMax m;
        m.prepare (4);
        m.reset (std::numeric_limits<float>::lowest());
        const float in[]       = { -5.0f, -7.0f, -6.0f, -8.0f, -8.0f, -8.0f, -8.0f };
        const float expected[] = { -5.0f, -5.0f, -5.0f, -5.0f, -6.0f, -6.0f, -8.0f };
        for (int i = 0; i < 7; ++i)
        {
            const float y = m.push (in[i]);
            CHECK_MSG (y == expected[i], "step %d: got %g, expected %g", i, static_cast<double> (y), static_cast<double> (expected[i]));
        }
    }
    {
        // Out-of-range lengths are treated as 1, and a default-constructed object is usable as it is.
        SlidingMax m;
        CHECK (m.length() == 1);
        CHECK (m.push (-2.5f) == -2.5f);
        m.prepare (0);
        CHECK (m.length() == 1);
        m.prepare (-7);
        CHECK (m.length() == 1);
        CHECK (m.push (4.0f) == 4.0f);
        CHECK (m.push (-4.0f) == -4.0f);
    }
}

void testSlidingMaxImpulse()
{
    // No latency: a single peak shows at once and is held for exactly L samples.
    for (int length : { 1, 2, 9, 64, 353, 1537 })
        for (float base : { 0.0f, -1.0f })
        {
            const int at = 3 * length + 1;
            std::vector<float> x (static_cast<size_t> (at + 3 * length + 10), base);
            x[static_cast<size_t> (at)] = 1.0f;

            SlidingMax m;
            m.prepare (length);
            m.reset (base);
            const auto y = runProcess (m, x);

            int wrong = 0;
            for (int n = 0; n < isize (y); ++n)
            {
                const float expected = (n >= at && n < at + length) ? 1.0f : base;
                if (bitsOf (y[static_cast<size_t> (n)]) != bitsOf (expected))
                    ++wrong;
            }
            CHECK_MSG (wrong == 0, "L=%d base=%g: %d samples differ from a held impulse", length, static_cast<double> (base), wrong);
        }
}

void testSlidingMaxAgainstBruteForce()
{
    const int n = 12000;
    auto quantised = testutil::noise (n, 21, 1.0f);
    for (auto& v : quantised)
        v = std::round (v * 4.0f) * 0.25f;         // many equal values
    std::vector<float> falling (static_cast<size_t> (n)), rising (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
    {
        falling[static_cast<size_t> (i)] = 1.0e6f - 80.0f * static_cast<float> (i);   // strictly falling: the queue fills up
        rising[static_cast<size_t> (i)] = -3.0f + 0.001f * static_cast<float> (i);
    }

    struct Case { const char* name; std::vector<float> x; float fill; };
    const std::vector<Case> cases = {
        { "noise",            testutil::noise (n, 20, 1.0f),             0.0f },
        { "noise, high fill", testutil::noise (n, 22, 1.0f),             0.5f },
        { "loud noise",       testutil::noise (n, 23, 1.0e6f),           -1.0e6f },
        { "quantised",        quantised,                                 0.25f },
        { "falling",          falling,                                   0.0f },
        { "falling, no history", falling,                                std::numeric_limits<float>::lowest() },
        { "rising",           rising,                                    -3.0f },
        { "constant",         std::vector<float> (static_cast<size_t> (n), 0.75f), 0.0f },
        { "short runs",       decayWithJumps (n, 24, 97u, -0.5f),        0.0f },
        { "long runs",        decayWithJumps (n, 25, 2500u, -0.5f),      -10.0f },
        { "sine",             testutil::sine (n, 31.0, 48000.0, 3.0f),   0.0f },
    };

    for (int length : { 1, 2, 3, 4, 5, 7, 8, 9, 16, 17, 31, 64, 65, 255, 353, 1000, 1537 })
    {
        SlidingMax m;
        m.prepare (length);
        CHECK (m.length() == length);

        for (const auto& c : cases)
        {
            const auto expected = refSlidingMax (c.x, length, c.fill);
            m.reset (c.fill);
            const auto got = runProcess (m, c.x);
            CHECK_MSG (sameBits (got, expected), "L=%d, %s: differs from the brute-force maximum", length, c.name);
        }
    }
}

void testSlidingMaxStreaming()
{
    for (int length : { 1, 2, 7, 64, 385, 1537 })
    {
        SlidingMax m;
        m.prepare (length);
        const auto x = decayWithJumps (20000, 40u + static_cast<uint32_t> (length), 301u, -0.25f);
        checkStreaming (m, [&] { m.reset (0.125f); }, x, "SlidingMax", length);

        // The streamed result is also the right one.
        m.reset (0.125f);
        CHECK (sameBits (runBlocksInPlace (m, x, 97, 5), refSlidingMax (x, length, 0.125f)));
    }
}

void testSlidingMaxResetAndPrepare()
{
    const auto x = testutil::noise (5000, 50, 2.0f);
    SlidingMax m;
    m.prepare (129);

    // Dirty the state, then reset: the result must be that of a fresh run.
    (void) runProcess (m, testutil::noise (777, 51, 100.0f));
    {
        AllocGuard guard;
        m.reset (-2.0f);
        CHECK (guard.count() == 0);
    }
    CHECK (sameBits (runProcess (m, x), refSlidingMax (x, 129, -2.0f)));

    // Preparing again for another length, longer or shorter, starts clean with fill 0.
    for (int length : { 1000, 3, 1, 40 })
    {
        m.prepare (length);
        CHECK (m.length() == length);
        CHECK (sameBits (runProcess (m, x), refSlidingMax (x, length, 0.0f)));
    }

    // No allocation in push() either.
    m.prepare (65);
    AllocGuard guard;
    float sink = 0.0f;
    for (float v : x)
        sink += m.push (v);
    CHECK (guard.count() == 0);
    CHECK (std::isfinite (sink));
}

void testSlidingMaxExtremes()
{
    for (int length : { 1, 9, 1537 })
    {
        SlidingMax m;
        m.prepare (length);

        const std::vector<float> zeros (4000, 0.0f);
        const auto silent = runProcess (m, zeros);
        CHECK (sameBits (silent, zeros));

        const auto loud = testutil::noise (20000, 60, 1.0e6f);
        m.reset();
        const auto y = runProcess (m, loud);
        CHECK (allFinite (y));
        CHECK (testutil::maxAbs (y) <= 1.0e6);

        // After the signal, silence comes back exactly once the window has emptied.
        const auto tail = runProcess (m, zeros);
        int nonZero = 0;
        for (int i = length - 1; i < isize (tail); ++i)
            if (bitsOf (tail[static_cast<size_t> (i)]) != 0u)
                ++nonZero;
        CHECK_MSG (nonZero == 0, "L=%d: %d non-zero samples after the window emptied", length, nonZero);
    }
}

//======================================================================================================
// HannSmoother

void testHannHandWorked()
{
    // L = 3: the weights are 1/6, 2/3, 1/6.
    HannSmoother s;
    s.prepare (3);
    CHECK (s.length() == 3);
    CHECK (s.delay() == 1);
    const float in[]        = { 6.0f, 0.0f, 0.0f, 12.0f, 0.0f, 0.0f, 0.0f, -3.0f, 6.0f, 0.0f, 0.0f, 0.0f };
    const double expected[] = { 1.0,  4.0,  1.0,  2.0,   8.0,  2.0,  0.0,  -0.5,  -1.0, 3.5,  1.0,  0.0 };
    for (int i = 0; i < 12; ++i)
        CHECK_NEAR (s.push (in[i]), expected[i], 1.0e-6);

    // L = 1 returns its input untouched, bit for bit, whatever it is.
    HannSmoother one;
    CHECK (one.length() == 1);
    CHECK (one.delay() == 0);
    one.prepare (1);
    CHECK (one.length() == 1);
    CHECK (one.delay() == 0);
    for (float v : { 1.0f, -0.0f, 3.0e-39f, -1.0e6f, 1.0e-35f, std::numeric_limits<float>::infinity() })
        CHECK (bitsOf (one.push (v)) == bitsOf (v));

    // Lengths outside the contract: below 1 becomes 1, even becomes the next odd length.
    HannSmoother odd;
    odd.prepare (0);
    CHECK (odd.length() == 1);
    odd.prepare (-4);
    CHECK (odd.length() == 1);
    odd.prepare (8);
    CHECK (odd.length() == 9);
    CHECK (odd.delay() == 4);
}

void testHannImpulseResponse()
{
    for (int length : { 3, 5, 7, 65, 385, 1537 })
    {
        const auto w = hannWeights (length);

        // The reference weights themselves: positive, symmetric, summing to one.
        double sum = 0.0;
        bool positive = true, symmetric = true;
        for (int m = 0; m < length; ++m)
        {
            sum += w[static_cast<size_t> (m)];
            positive = positive && w[static_cast<size_t> (m)] > 0.0;
            symmetric = symmetric && std::abs (w[static_cast<size_t> (m)] - w[static_cast<size_t> (length - 1 - m)]) < 1.0e-15;
        }
        CHECK_NEAR (sum, 1.0, 1.0e-12);
        CHECK (positive);
        CHECK (symmetric);

        HannSmoother s;
        s.prepare (length);
        CHECK (s.length() == length);
        CHECK (s.delay() == (length - 1) / 2);

        // The impulse lands at different points of the internal schedule.
        for (int at : { 0, 1, length / 2, length - 1, length, length + 1, 2 * length + 5, 7 * length - 1 })
        {
            std::vector<float> x (static_cast<size_t> (at + 3 * length), 0.0f);
            x[static_cast<size_t> (at)] = 1.0f;
            s.reset();
            const auto y = runProcess (s, x);

            double worst = 0.0, total = 0.0, centroid = 0.0, asym = 0.0;
            int outside = 0, notPositive = 0, peakAt = -1;
            float peak = 0.0f;
            for (int n = 0; n < isize (y); ++n)
            {
                const float v = y[static_cast<size_t> (n)];
                const int m = n - at;
                if (m < 0 || m >= length)
                {
                    if (bitsOf (v) != 0u) ++outside;      // exact silence before and after the window
                    continue;
                }
                const double want = w[static_cast<size_t> (m)];
                worst = std::max (worst, std::abs (v - want) - 2.5e-7 * want);
                if (! (v > 0.0f)) ++notPositive;
                total += v;
                centroid += static_cast<double> (m) * v;
                asym = std::max (asym, static_cast<double> (std::abs (v - y[static_cast<size_t> (at + length - 1 - m)])));
                if (v > peak) { peak = v; peakAt = m; }
            }
            CHECK_MSG (worst <= 1.0e-14, "L=%d impulse at %d: response is off the closed form by %.3g beyond float rounding", length, at, worst);
            CHECK_MSG (outside == 0, "L=%d impulse at %d: %d non-zero samples outside the window", length, at, outside);
            CHECK_MSG (notPositive == 0, "L=%d impulse at %d: %d weights are not positive", length, at, notPositive);
            CHECK_NEAR (total, 1.0, 1.0e-6);
            CHECK_MSG (asym <= 2.5e-7 * peak, "L=%d impulse at %d: asymmetry %.3g", length, at, asym);
            // delay(): the response is centred on it.
            CHECK_MSG (peakAt == s.delay(), "L=%d impulse at %d: peak at %d, delay() says %d", length, at, peakAt, s.delay());
            CHECK_NEAR (centroid / total, static_cast<double> (s.delay()), 1.0e-4);
        }
    }
}

void testHannDelayOnRamp()
{
    // A symmetric unity-gain average delays a straight line by exactly its group delay.
    for (int length : { 3, 7, 65, 385, 1537 })
    {
        HannSmoother s;
        s.prepare (length);
        const int n = 6 * length + 100;
        std::vector<float> x (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
            x[static_cast<size_t> (i)] = 3.0f + 0.25f * static_cast<float> (i);
        const auto y = runProcess (s, x);

        double worst = 0.0;
        for (int i = length - 1; i < n; ++i)
            worst = std::max (worst, static_cast<double> (std::abs (y[static_cast<size_t> (i)] - x[static_cast<size_t> (i - s.delay())])));
        CHECK_MSG (worst <= 1.0e-6 * testutil::maxAbs (x), "L=%d: ramp is off by %.3g when shifted by delay()", length, worst);

        // One sample more or less is clearly wrong, so the check above can tell.
        const size_t probe = static_cast<size_t> (n - 1);
        CHECK (std::abs (y[probe] - x[probe - static_cast<size_t> (s.delay()) - 1]) > 0.2f);
    }
}

void testHannUnityGainIsExact()
{
    // A window full of one value must return that value to the last bit: the brick-wall guarantee of
    // the look-ahead envelope rests on the held maximum passing through unchanged.
    for (int length : { 3, 7, 65, 385, 1537 })
        for (float c : { 1.0f, 0.1f, 24.0f, 1.0e6f, -3.7f, 1.0e-20f, 123456.789f, 0.333333343f })
        {
            HannSmoother s;
            s.prepare (length);
            const std::vector<float> x (static_cast<size_t> (6 * length + 11), c);

            const auto fromZero = runProcess (s, x);
            int wrong = 0;
            for (int i = length - 1; i < isize (x); ++i)
                if (bitsOf (fromZero[static_cast<size_t> (i)]) != bitsOf (c)) ++wrong;
            CHECK_MSG (wrong == 0, "L=%d c=%g: %d samples differ from the constant once the window is full", length, static_cast<double> (c), wrong);

            // While the window fills, the output moves monotonically from 0 towards c.
            bool monotonic = true;
            for (int i = 1; i < length; ++i)
                monotonic = monotonic && std::abs (fromZero[static_cast<size_t> (i)]) >= std::abs (fromZero[static_cast<size_t> (i - 1)]);
            CHECK (monotonic);

            s.reset (c);
            const auto fromFill = runProcess (s, x);
            wrong = 0;
            for (float v : fromFill)
                if (bitsOf (v) != bitsOf (c)) ++wrong;
            CHECK_MSG (wrong == 0, "L=%d c=%g: %d samples differ from the constant after reset (c)", length, static_cast<double> (c), wrong);
        }
}

/** Smallest stride >= wanted that shares no factor with the window length, so every phase of the
    internal schedule is visited. */
int coprimeStride (long wanted, int length)
{
    int stride = static_cast<int> (std::max (1L, wanted));
    while (std::gcd (stride, length) != 1)
        ++stride;
    return stride;
}

void testHannLongRunAgainstDirectConvolution()
{
    // 5 million samples and more, far beyond the point where an unsynchronised running sum would have
    // shown its drift, compared with the plain O(L) convolution.
    const int total = 5200000;
    const int lengths[] = { 1, 3, 7, 65, 385, 1537 };
    const int maxLength = 1537;

    std::vector<float> padded (static_cast<size_t> (maxLength - 1), 0.0f);
    {
        const auto x = programme (total, 4242);
        padded.insert (padded.end(), x.begin(), x.end());
    }
    const float* const x = padded.data() + (maxLength - 1);

    double scale = 0.0;
    for (int n = 0; n < total; ++n)
        scale = std::max (scale, static_cast<double> (std::abs (x[n])));
    CHECK (scale > 1.0 && scale < 2.0);

    std::vector<float> y (static_cast<size_t> (total));

    for (int length : lengths)
    {
        HannSmoother s;
        s.prepare (length);

        long allocs = 0;
        testutil::forRandomBlocks (total, 4096, 900u + static_cast<uint32_t> (length), [&] (int offset, int n)
        {
            AllocGuard guard;
            s.process (x + offset, y.data() + offset, n);
            allocs += guard.count();
        });
        CHECK (allocs == 0);

        const auto w = hannWeights (length);
        const long budget = 120000000L;     // reference operations per length in the reduced build
        const int stride = kFullReference ? 1 : coprimeStride ((static_cast<long> (total) * length + budget - 1) / budget, length);

        double errAll = 0.0, errEarly = 0.0, errLate = 0.0;
        long compared = 0;
        bool finite = true;
        for (int n = 0; n < total; n += stride)
        {
            const float got = y[static_cast<size_t> (n)];
            finite = finite && std::isfinite (got);
            const double e = std::abs (static_cast<double> (got) - directHannAt (x + n, w.data(), length));
            errAll = std::max (errAll, e);
            if (n < total / 10)      errEarly = std::max (errEarly, e);
            if (n >= total - total / 10) errLate = std::max (errLate, e);
            ++compared;
        }

        std::printf ("  HannSmoother L=%-4d  %ld of %d samples compared, max error %.3g (first tenth %.3g, last tenth %.3g), scale %.3g\n",
                     length, compared, total, errAll, errEarly, errLate, scale);

        CHECK (finite);
        // The required bound...
        CHECK_MSG (errAll <= 1.0e-5 * scale, "L=%d: max error %.3g", length, errAll);
        // ...and what double-precision state really gives: nothing beyond the rounding of the float output.
        CHECK_MSG (errAll <= 2.0e-7 * scale, "L=%d: max error %.3g is above float rounding", length, errAll);
        // No growth over time.
        CHECK_MSG (errLate <= 1.5 * errEarly + 1.0e-9 * scale, "L=%d: error grew from %.3g to %.3g", length, errEarly, errLate);
        if (length == 1)
            CHECK (errAll == 0.0);
    }
}

void testHannKeepsSign()
{
    for (int length : { 3, 7, 65, 385, 1537 })
    {
        const int n = 120000;
        auto x = sparseSpikes (n, 70u + static_cast<uint32_t> (length));
        for (int i = 0; i < n; ++i)
            if ((i / (3 * length)) % 2 == 1)
                x[static_cast<size_t> (i)] = 0.0f;      // silences longer than the window, whatever its length
        const double scale = testutil::maxAbs (x);
        CHECK (scale > 1.0e5);

        HannSmoother s;
        s.prepare (length);
        const auto y = runBlocksInPlace (s, x, 512, 9);
        const auto expected = refHann (x, length, 0.0f);

        int negative = 0, notSilent = 0, lost = 0, sinceNonZero = length, silentWindows = 0;
        for (int i = 0; i < n; ++i)
        {
            const float v = y[static_cast<size_t> (i)];
            sinceNonZero = x[static_cast<size_t> (i)] != 0.0f ? 0 : sinceNonZero + 1;
            if (! (v >= 0.0f) || std::signbit (v)) ++negative;
            if (sinceNonZero >= length)                                       // window holds zeros only
            {
                ++silentWindows;
                if (bitsOf (v) != 0u) ++notSilent;
            }
            if (sinceNonZero < length && expected[static_cast<size_t> (i)] > 1.0e-3 && ! (v > 0.0f)) ++lost;
        }
        CHECK (silentWindows > 1000 && n - silentWindows > 1000);            // both situations really occur
        CHECK_MSG (negative == 0, "L=%d: %d negative outputs for non-negative input", length, negative);
        CHECK_MSG (notSilent == 0, "L=%d: %d non-zero outputs while the window was all zero", length, notSilent);
        CHECK_MSG (lost == 0, "L=%d: %d clearly positive outputs were zeroed", length, lost);
        CHECK_MSG (maxError (y, expected) <= 1.0e-6 * scale, "L=%d: error %.3g against the direct convolution", length, maxError (y, expected));

        // The mirror image: non-positive input gives the negated output, never above zero.
        std::vector<float> mirrored (x.size());
        for (size_t i = 0; i < x.size(); ++i)
            mirrored[i] = -x[i];
        s.reset();
        const auto ym = runBlocksInPlace (s, mirrored, 512, 9);
        int positive = 0, notMirrored = 0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            if (! (ym[i] <= 0.0f)) ++positive;
            if (! (ym[i] == -y[i])) ++notMirrored;
        }
        CHECK_MSG (positive == 0, "L=%d: %d positive outputs for non-positive input", length, positive);
        CHECK_MSG (notMirrored == 0, "L=%d: %d outputs are not the mirror image", length, notMirrored);
    }
}

void testHannStreaming()
{
    for (int length : { 1, 3, 7, 65, 385, 1537 })
    {
        HannSmoother s;
        s.prepare (length);
        const auto x = programme (30000, 80u + static_cast<uint32_t> (length));
        checkStreaming (s, [&] { s.reset (0.5f); }, x, "HannSmoother", length);

        // push() does not allocate either, and reset() neither.
        AllocGuard guard;
        s.reset (-1.0f);
        float sink = 0.0f;
        for (int i = 0; i < 5000; ++i)
            sink += s.push (x[static_cast<size_t> (i)]);
        CHECK (guard.count() == 0);
        CHECK (std::isfinite (sink));
    }
}

void testHannResetAndFill()
{
    for (int length : { 3, 65, 1537 })
    {
        const auto x = testutil::noise (4 * length + 3000, 90u + static_cast<uint32_t> (length), 2.0f);
        HannSmoother s;
        s.prepare (length);

        for (float fill : { 0.0f, 2.5f, -40.0f })
        {
            // Dirty the state at an awkward point of the schedule, then reset.
            (void) runProcess (s, testutil::noise (length + length / 2 + 1, 91, 1000.0f));
            s.reset (fill);
            const auto y = runProcess (s, x);
            const auto expected = refHann (x, length, fill);
            const double scale = std::max (testutil::maxAbs (x), static_cast<double> (std::abs (fill)));
            CHECK_MSG (maxError (y, expected) <= 1.0e-6 * scale, "L=%d fill=%g: error %.3g after reset (fill)", length, static_cast<double> (fill), maxError (y, expected));

            // The first output already carries the fill: w[0] * x[0] + (1 - w[0]) * fill.
            const double w0 = hannWeights (length)[0];
            CHECK_NEAR (y[0], w0 * x[0] + (1.0 - w0) * fill, 1.0e-6 * scale);

            // And the same input after the same reset gives the same bits again.
            s.reset (fill);
            CHECK (sameBits (runProcess (s, x), y));
        }

        // Preparing again for another length starts clean with fill 0.
        s.prepare (length + 2);
        CHECK (s.length() == length + 2);
        const auto again = runProcess (s, x);
        CHECK (maxError (again, refHann (x, length + 2, 0.0f)) <= 1.0e-6 * testutil::maxAbs (x));
    }
}

void testHannSilenceAndStateDecay()
{
    for (int length : { 3, 7, 65, 385, 1537 })
    {
        HannSmoother s;
        s.prepare (length);

        // Silence in, exact silence out.
        const std::vector<float> zeros (static_cast<size_t> (5 * length + 100), 0.0f);
        CHECK (sameBits (runProcess (s, zeros), zeros));

        // Very loud signal, then silence. The output is exactly zero as soon as the window holds zeros only.
        const auto loud = testutil::noise (5 * length + 13, 100u + static_cast<uint32_t> (length), 1.0e6f);
        const auto loudOut = runProcess (s, loud);
        CHECK (allFinite (loudOut));
        CHECK (maxError (loudOut, refHann (loud, length, 0.0f)) <= 1.0e-6 * 1.0e6);

        const int silence = 2 * length - 1;     // after this many zeros the state itself must be clean
        const std::vector<float> gap (static_cast<size_t> (silence), 0.0f);
        const auto gapOut = runProcess (s, gap);
        int ringing = 0;
        for (int i = length - 1; i < silence; ++i)
            if (bitsOf (gapOut[static_cast<size_t> (i)]) != 0u) ++ringing;
        CHECK_MSG (ringing == 0, "L=%d: %d non-zero samples after the window emptied", length, ringing);

        // A probe 180 dB below the earlier signal. Any residue left in the running sums would swamp it.
        const auto probe = testutil::noise (4 * length + 50, 101, 1.0e-12f);
        const auto probeOut = runProcess (s, probe);
        const auto probeExpected = refHann (probe, length, 0.0f);
        CHECK_MSG (maxError (probeOut, probeExpected) <= 1.0e-6 * 1.0e-12,
                   "L=%d: error %.3g on a 1e-12 probe after a 1e6 signal (state did not decay to zero)", length, maxError (probeOut, probeExpected));

        // Bit-identical to an instance that has only ever seen zeros for the same number of samples.
        HannSmoother fresh;
        fresh.prepare (length);
        const std::vector<float> lead (loud.size() + gap.size(), 0.0f);
        (void) runProcess (fresh, lead);
        CHECK_MSG (sameBits (runProcess (fresh, probe), probeOut), "L=%d: state after silence differs from a clean state", length);
    }
}

void testHannExtremes()
{
    for (int length : { 3, 65, 1537 })
    {
        HannSmoother s;
        s.prepare (length);

        // Full-scale square wave at +-1e6 and loud noise: finite and accurate.
        std::vector<float> x = testutil::noise (40000, 110u + static_cast<uint32_t> (length), 1.0e6f);
        for (int i = 0; i < 8000; ++i)
            x[static_cast<size_t> (i)] = (i / 37) % 2 == 0 ? 1.0e6f : -1.0e6f;
        const auto y = runBlocksInPlace (s, x, 300, 4);
        CHECK (allFinite (y));
        CHECK (testutil::maxAbs (y) <= 1.0e6 * (1.0 + 1.0e-6));
        CHECK_MSG (maxError (y, refHann (x, length, 0.0f)) <= 1.0e-6 * 1.0e6, "L=%d: error %.3g at 1e6 input", length, maxError (y, refHann (x, length, 0.0f)));

        // Outputs too small to matter come out as exact zero, not as denormals.
        s.reset();
        const std::vector<float> tiny (static_cast<size_t> (3 * length), 1.0e-36f);
        const auto tinyOut = runProcess (s, tiny);
        int denormal = 0;
        for (float v : tinyOut)
            if (v != 0.0f && std::abs (v) < 1.0e-30f) ++denormal;
        CHECK (denormal == 0);

        // A NaN or Inf does not poison the smoother for ever: 2L samples later it is clean again.
        for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
        {
            s.reset();
            std::vector<float> z = testutil::noise (8 * length + 200, 111, 1.0f);
            const int at = 2 * length + length / 3;
            z[static_cast<size_t> (at)] = bad;
            const auto zy = runProcess (s, z);
            z[static_cast<size_t> (at)] = 0.0f;                 // the reference never looks at it after at + L
            const auto expected = refHann (z, length, 0.0f);
            CHECK_MSG (maxError (zy, expected, at + 2 * length) <= 1.0e-6, "L=%d: not recovered 2L samples after a bad input", length);
            CHECK (! std::isfinite (zy[static_cast<size_t> (at)]));  // it was really there
        }
    }
}

//======================================================================================================
// DelayLine

std::vector<float> awkwardFloats (int n, uint32_t seed)
{
    auto x = testutil::noise (n, seed, 1.0f);
    const float special[] = {
        -0.0f, 1.0e-40f, -3.0e-45f,
        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::max(), std::numeric_limits<float>::min(),
        floatFromBits (0x7fc12345u), floatFromBits (0xffc00001u)     // quiet NaNs with payloads
    };
    for (int i = 0; i < n; i += 13)
        x[static_cast<size_t> (i)] = special[(i / 13) % 9];
    return x;
}

void testDelayLine()
{
    {
        DelayLine d;        // default-constructed: no delay
        CHECK (d.delay() == 0);
        CHECK (bitsOf (d.push (-0.0f)) == bitsOf (-0.0f));
        d.prepare (-3);
        CHECK (d.delay() == 0);
    }

    for (int delay : { 0, 1, 2, 3, 64, 1000, 4801 })
    {
        DelayLine d;
        d.prepare (delay);
        CHECK (d.delay() == delay);

        const auto x = awkwardFloats (3 * delay + 700, 120u + static_cast<uint32_t> (delay));

        // Expected: `delay` zeros, then the input, bit for bit.
        std::vector<float> expected (x.size(), 0.0f);
        std::copy (x.begin(), x.end() - delay, expected.begin() + delay);

        CHECK_MSG (sameBits (runProcess (d, x), expected), "D=%d: process() is not a bit-exact delayed copy", delay);
        d.reset();
        CHECK_MSG (sameBits (runPush (d, x), expected), "D=%d: push() is not a bit-exact delayed copy", delay);

        long allocs = 0;
        for (int maxBlock : { 1, 3, 64, 5000 })
        {
            d.reset();
            CHECK_MSG (sameBits (runBlocksInPlace (d, x, maxBlock, 6u + static_cast<uint32_t> (maxBlock), &allocs), expected),
                       "D=%d: in-place random blocks (max %d) differ", delay, maxBlock);
        }
        CHECK_MSG (allocs == 0, "D=%d: %ld allocations in process()", delay, allocs);

        // Latency: an impulse comes out exactly delay() samples later and nowhere else.
        d.reset();
        std::vector<float> impulse (static_cast<size_t> (2 * delay + 50), 0.0f);
        impulse[17] = 1.0f;
        const auto y = runProcess (d, impulse);
        int wrong = 0;
        for (int i = 0; i < isize (y); ++i)
            if (y[static_cast<size_t> (i)] != (i == 17 + d.delay() ? 1.0f : 0.0f)) ++wrong;
        CHECK_MSG (wrong == 0, "D=%d: impulse is not at delay()", delay);

        // reset() empties it without allocating: what was inside never comes out.
        (void) runProcess (d, testutil::noise (delay + 5, 121, 1.0f));
        {
            AllocGuard guard;
            d.reset();
            (void) d.push (0.0f);
            CHECK (guard.count() == 0);
        }
        const std::vector<float> zeros (static_cast<size_t> (delay + 20), 0.0f);
        CHECK_MSG (sameBits (runProcess (d, zeros), zeros), "D=%d: reset() left samples behind", delay);

        // Silence returns exactly once the line has emptied.
        (void) runProcess (d, testutil::noise (delay + 5, 122, 1.0e6f));
        const auto tail = runProcess (d, std::vector<float> (static_cast<size_t> (2 * delay + 20), 0.0f));
        int ringing = 0;
        for (int i = delay; i < isize (tail); ++i)
            if (bitsOf (tail[static_cast<size_t> (i)]) != 0u) ++ringing;
        CHECK (ringing == 0);
    }

    // Preparing again changes the delay and clears the line.
    DelayLine d;
    d.prepare (10);
    (void) runProcess (d, testutil::noise (100, 123, 1.0f));
    d.prepare (4);
    CHECK (d.delay() == 4);
    const float in[]       = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
    const float expected[] = { 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 2.0f };
    for (int i = 0; i < 6; ++i)
        CHECK (d.push (in[i]) == expected[i]);
}

//======================================================================================================
// The three together, the way the look-ahead envelope uses them, at every supported sample rate

void testEnvelopeChain (double sampleRate, double holdSec)
{
    const int w = roundToInt (holdSec * sampleRate);
    const int length = 2 * w + 1;
    const int extra = 5;
    const int latency = 2 * w + extra;

    SlidingMax hold;
    HannSmoother attack;
    DelayLine align;
    hold.prepare (length);
    attack.prepare (length);
    align.prepare (extra);
    CHECK (hold.length() == length);
    CHECK (attack.length() == length);
    CHECK (attack.delay() == w);
    CHECK (align.delay() == extra);

    long allocs = 0;
    auto run = [&] (const std::vector<float>& d, uint32_t seed)
    {
        hold.reset();
        attack.reset();
        align.reset();
        std::vector<float> g = d;
        testutil::forRandomBlocks (isize (d), 512, seed, [&] (int offset, int n)
        {
            float* const p = g.data() + offset;
            AllocGuard guard;
            hold.process (p, p, n);
            attack.process (p, p, n);
            align.process (p, p, n);
            allocs += guard.count();
        });
        return g;
    };

    // One isolated peak: the gain reduction reaches exactly the peak, exactly `latency` samples later,
    // is symmetric around that point and is exactly zero outside the look-ahead and hold span.
    {
        const int at = 3 * length + 7;
        const float peak = 7.25f;
        std::vector<float> d (static_cast<size_t> (at + 6 * length + 50), 0.0f);
        d[static_cast<size_t> (at)] = peak;
        const auto g = run (d, 1);

        const int first = at + extra, centre = at + latency, last = at + 4 * w + extra;
        int outside = 0, inside = 0;
        double asym = 0.0;
        for (int n = 0; n < isize (g); ++n)
        {
            const float v = g[static_cast<size_t> (n)];
            if (n < first || n > last)
            {
                if (bitsOf (v) != 0u) ++outside;
            }
            else
            {
                if (! (v > 0.0f && v <= peak)) ++inside;
                asym = std::max (asym, static_cast<double> (std::abs (v - g[static_cast<size_t> (first + last - n)])));
            }
        }
        CHECK_MSG (outside == 0, "fs=%.0f W=%d: %d non-zero samples outside the span", sampleRate, w, outside);
        CHECK_MSG (inside == 0, "fs=%.0f W=%d: %d samples inside the span are not in (0, peak]", sampleRate, w, inside);
        CHECK_MSG (bitsOf (g[static_cast<size_t> (centre)]) == bitsOf (peak), "fs=%.0f W=%d: got %.9g at the latency point, expected the peak %.9g",
                   sampleRate, w, static_cast<double> (g[static_cast<size_t> (centre)]), static_cast<double> (peak));
        CHECK_MSG (asym <= 1.0e-6 * peak, "fs=%.0f W=%d: asymmetry %.3g", sampleRate, w, asym);
    }

    // Dense demand: never less than the demand `latency` samples earlier, and equal to hold + Hann mean
    // + delay computed the slow way.
    {
        const int n = 8 * length + 6000;
        const auto d = demand (n, 130u + static_cast<uint32_t> (w));
        const double scale = testutil::maxAbs (d);
        CHECK (scale > 6.0);
        const auto g = run (d, 2);

        const auto held = refSlidingMax (d, length, 0.0f);
        const auto smoothed = refHann (held, length, 0.0f);
        double worst = 0.0;
        int under = 0;
        for (int i = 0; i < n; ++i)
        {
            const double expected = i >= extra ? smoothed[static_cast<size_t> (i - extra)] : 0.0;
            worst = std::max (worst, std::abs (g[static_cast<size_t> (i)] - expected));
            if (i >= latency && ! (g[static_cast<size_t> (i)] >= d[static_cast<size_t> (i - latency)] * (1.0f - 1.0e-6f)))
                ++under;
        }
        CHECK_MSG (worst <= 1.0e-6 * scale, "fs=%.0f W=%d: error %.3g against the slow chain", sampleRate, w, worst);
        CHECK_MSG (under == 0, "fs=%.0f W=%d: %d samples fall below the demand they must cover", sampleRate, w, under);

        // Same result for another block split.
        CHECK (sameBits (run (d, 3), g));
    }

    CHECK_MSG (allocs == 0, "fs=%.0f W=%d: %ld allocations in process()", sampleRate, w, allocs);
}

//======================================================================================================
// Cost per sample, for information only (no pass/fail: timing depends on the machine)

template <class Module>
double nanosPerSample (Module& m, const std::vector<float>& x, std::vector<float>& y)
{
    const auto t0 = std::chrono::steady_clock::now();
    for (int offset = 0; offset + 512 <= isize (x); offset += 512)
        m.process (x.data() + offset, y.data() + offset, 512);
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::nano> (t1 - t0).count() / static_cast<double> (x.size());
}

void printCost()
{
    const int n = 512 * 4000;
    const auto noise = testutil::noise (n, 140, 1.0f);
    const auto runs = decayWithJumps (n, 141, 2500u, 0.0f);
    std::vector<float> y (static_cast<size_t> (n));
    for (int length : { 9, 385, 1537 })
    {
        SlidingMax m;
        HannSmoother s;
        DelayLine d;
        m.prepare (length);
        s.prepare (length);
        d.prepare (length);
        const double maxNoise = nanosPerSample (m, noise, y);
        const double maxRuns = nanosPerSample (m, runs, y);
        const double hann = nanosPerSample (s, noise, y);
        const double delay = nanosPerSample (d, noise, y);
        std::printf ("  cost at L=%-4d  SlidingMax %.2f ns/sample (noise) %.2f (long falling runs), HannSmoother %.2f, DelayLine %.2f\n",
                     length, maxNoise, maxRuns, hann, delay);
    }
}

} // namespace

int main()
{
    testAllocGuardSeesAllocations();

    testSlidingMaxHandWorked();
    testSlidingMaxImpulse();
    testSlidingMaxAgainstBruteForce();
    testSlidingMaxStreaming();
    testSlidingMaxResetAndPrepare();
    testSlidingMaxExtremes();

    testHannHandWorked();
    testHannImpulseResponse();
    testHannDelayOnRamp();
    testHannUnityGainIsExact();
    testHannKeepsSign();
    testHannStreaming();
    testHannResetAndFill();
    testHannSilenceAndStateDecay();
    testHannExtremes();
    testHannLongRunAgainstDirectConvolution();

    testDelayLine();

    // Hold half-windows of the default envelope family, shortest to longest, at every supported rate.
    for (double sampleRate : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        for (double holdSec : { 0.00003, 0.001, 0.004 })
            testEnvelopeChain (sampleRate, holdSec);

    if (kFullReference)
        printCost();

    return testutil::finish ("test_util_time");
}
