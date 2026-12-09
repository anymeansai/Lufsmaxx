// Tests for BandAllocator, TransientDetector and StereoLinker.
//
// Expected numbers are worked out by hand in the comments or recomputed here in double precision
// from the definition. The module's output is only compared with itself where that is the property
// under test (block-size invariance, scaling, state after silence).

#include "TestUtil.h"

#include "lufsmaxx/BandAllocator.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <type_traits>

using namespace lufsmaxx;
using testutil::AllocGuard;

namespace {

constexpr int kMaxBlock = 512;
const float kInf = std::numeric_limits<float>::infinity();
const float kNan = std::numeric_limits<float>::quiet_NaN();
const float kBig = std::numeric_limits<float>::max();

using Bands = std::array<std::vector<float>, kNumBands>;    // [band][sample]
using Sample = std::array<float, kNumBands>;                // the four bands of one sample

//======================================================================================================
// BandAllocator

/** Runs the allocator in blocks (one block when maxBlock is 0) and proves it does not allocate. */
Bands allocate (const Bands& x, const float* ceiling, const AllocatorTuning& tuning, int maxBlock = 0)
{
    const int n = static_cast<int> (x[0].size());
    Bands d;
    for (auto& v : d) v.assign (static_cast<size_t> (n), -1.0f);

    auto block = [&] (int offset, int count)
    {
        const float* in[kNumBands];
        float* out[kNumBands];
        for (size_t b = 0; b < kNumBands; ++b) { in[b] = x[b].data() + offset; out[b] = d[b].data() + offset; }
        AllocGuard guard;
        BandAllocator::process (in, ceiling != nullptr ? ceiling + offset : nullptr, out, count, tuning);
        CHECK (guard.count() == 0);
    };

    if (maxBlock > 0) testutil::forRandomBlocks (n, maxBlock, 7, block);
    else              block (0, n);
    return d;
}

Sample allocateOne (const Sample& x, float ceiling, const AllocatorTuning& tuning = {})
{
    Bands in;
    for (size_t b = 0; b < kNumBands; ++b) in[b] = { x[b] };
    const Bands d = allocate (in, &ceiling, tuning);
    return { d[0][0], d[1][0], d[2][0], d[3][0] };
}

AllocatorTuning weights (float w0, float w1, float w2, float w3)
{
    AllocatorTuning t;
    t.weight[0] = w0; t.weight[1] = w1; t.weight[2] = w2; t.weight[3] = w3;
    return t;
}

/** Magnitude of a band sample after its demand has been applied. */
double levelAfter (float x, float demandDb) { return std::abs (static_cast<double> (x)) * std::pow (10.0, -static_cast<double> (demandDb) / 20.0); }

bool allZero (const Sample& d) { return d[0] == 0.0f && d[1] == 0.0f && d[2] == 0.0f && d[3] == 0.0f; }

void testAllocatorHandCases()
{
    // Inside the ceiling, or exactly on it: nothing is reduced.
    for (const Sample& x : { Sample { 0.3f, 0.2f, -0.1f, 0.4f }, Sample { 0.25f, 0.25f, 0.25f, 0.25f },
                             Sample { -0.5f, -0.5f, 0.0f, 0.0f }, Sample { 3.0f, -2.5f, 0.0f, 0.0f } })
        CHECK (allZero (allocateOne (x, 1.0f)));

    // Four equal bands of the same sign: each ends at a quarter of the ceiling.
    for (float c : { 1.0f, 0.5f })
        for (float v : { 0.8f, -0.8f })
        {
            const Sample d = allocateOne ({ v, v, v, v }, c);
            for (size_t b = 0; b < kNumBands; ++b)
            {
                CHECK_NEAR (levelAfter (v, d[b]), 0.25 * c, 1e-6);
                CHECK_NEAR (d[b], 20.0 * std::log10 (0.8 / (0.25 * c)), 1e-5);
            }
        }

    // One loud band, three quiet ones. The equal share is 0.25; the quiet bands (0.1) are below it and
    // keep their samples, the loud one gets what they leave: 1 - 0.3 = 0.7.
    {
        const Sample d = allocateOne ({ 2.0f, 0.1f, 0.1f, 0.1f }, 1.0f);
        CHECK_NEAR (levelAfter (2.0f, d[0]), 0.7, 1e-6);
        CHECK_NEAR (d[0], 20.0 * std::log10 (2.0 / 0.7), 1e-5);
        CHECK (d[1] == 0.0f && d[2] == 0.0f && d[3] == 0.0f);
    }

    // Two loud bands. The quiet ones use 0.15, the loud ones share 0.85.
    {
        const Sample x { 2.0f, 1.5f, 0.1f, 0.05f };
        const Sample even = allocateOne (x, 1.0f);              // equal weights: 0.425 each
        CHECK_NEAR (levelAfter (x[0], even[0]), 0.425, 1e-6);
        CHECK_NEAR (levelAfter (x[1], even[1]), 0.425, 1e-6);
        CHECK (even[2] == 0.0f && even[3] == 0.0f);

        const Sample skew = allocateOne (x, 1.0f, weights (2.0f, 1.0f, 1.0f, 1.0f));   // 2L + L = 0.85
        CHECK_NEAR (levelAfter (x[0], skew[0]), 2.0 * 0.85 / 3.0, 1e-6);
        CHECK_NEAR (levelAfter (x[1], skew[1]), 0.85 / 3.0, 1e-6);
        CHECK (skew[2] == 0.0f && skew[3] == 0.0f);
    }

    // A loud band partly cancelled by an opposing one: sum 3 - 1.5 + 0.2 = 1.7. The opposing band is
    // left alone and makes room: budget 1 + 1.5 = 2.5, of which the small band uses 0.2, so the loud
    // one comes down to 2.3 and the sum to 2.3 - 1.5 + 0.2 = 1. The mirror image behaves the same.
    for (float sign : { 1.0f, -1.0f })
    {
        const Sample d = allocateOne ({ 3.0f * sign, -1.5f * sign, 0.2f * sign, 0.0f }, 1.0f);
        CHECK_NEAR (levelAfter (3.0f, d[0]), 2.3, 1e-6);
        CHECK (d[1] == 0.0f && d[2] == 0.0f && d[3] == 0.0f);
    }
}

/** Every property of the allocation, checked sample by sample on random bands and ceilings. */
void checkAllocation (const Bands& x, const float* ceiling, const AllocatorTuning& tuning, const Bands& d)
{
    int badValue = 0, reducedInside = 0, opposingReduced = 0, over = 0, under = 0, notWaterFilled = 0, overshoots = 0;

    for (size_t i = 0; i < x[0].size(); ++i)
    {
        const double c = ceiling != nullptr ? static_cast<double> (ceiling[i]) : 1.0;
        double in = 0.0, out = 0.0;
        bool anyReduced = false;
        for (size_t b = 0; b < kNumBands; ++b)
        {
            in += static_cast<double> (x[b][i]);
            out += (x[b][i] < 0.0f ? -1.0 : 1.0) * levelAfter (x[b][i], d[b][i]);
            if (! (d[b][i] >= 0.0f && std::isfinite (d[b][i]))) ++badValue;
            anyReduced = anyReduced || d[b][i] != 0.0f;
        }

        if (std::abs (in) <= c * (1.0 - 1e-12)) { if (anyReduced) ++reducedInside; continue; }
        if (std::abs (in) <= c * (1.0 + 1e-12)) continue;       // on the ceiling to rounding: either answer is right

        ++overshoots;
        if (std::abs (out) > c * (1.0 + 1e-5)) ++over;
        if (std::abs (out) < c * (1.0 - 1e-5)) ++under;         // reduced more than needed

        // Water-filling: all reduced bands sit at one weighted level, and no untouched band is above it.
        double level = -1.0;
        for (size_t b = 0; b < kNumBands; ++b)
        {
            const bool pushing = static_cast<double> (x[b][i]) * in > 0.0;
            if (! pushing && d[b][i] != 0.0f) ++opposingReduced;
            if (d[b][i] == 0.0f) continue;
            const double l = levelAfter (x[b][i], d[b][i]) / static_cast<double> (tuning.weight[b]);
            if (level < 0.0) level = l;
            else if (std::abs (l - level) > 1e-5 * level) ++notWaterFilled;
        }
        for (size_t b = 0; b < kNumBands; ++b)
            if (d[b][i] == 0.0f && static_cast<double> (x[b][i]) * in > 0.0
                && std::abs (static_cast<double> (x[b][i])) / static_cast<double> (tuning.weight[b]) > level * (1.0 + 1e-5))
                ++notWaterFilled;
    }

    CHECK_MSG (overshoots > 1000, "only %d overshooting samples", overshoots);
    CHECK_MSG (badValue == 0, "%d demands negative or not finite", badValue);
    CHECK_MSG (reducedInside == 0, "%d samples reduced although the sum was inside the ceiling", reducedInside);
    CHECK_MSG (opposingReduced == 0, "%d opposing bands reduced", opposingReduced);
    CHECK_MSG (over == 0, "%d sums above the ceiling", over);
    CHECK_MSG (under == 0, "%d sums below the ceiling", under);
    CHECK_MSG (notWaterFilled == 0, "%d samples not water-filled", notWaterFilled);
}

Bands scaled (const Bands& x, float k)
{
    Bands y = x;
    for (auto& band : y) for (auto& v : band) v *= k;
    return y;
}

double maxDifference (const Bands& a, const Bands& b)
{
    double m = 0.0;
    for (size_t band = 0; band < kNumBands; ++band)
        for (size_t i = 0; i < a[band].size(); ++i)
            m = std::max (m, std::abs (static_cast<double> (a[band][i]) - static_cast<double> (b[band][i])));
    return m;
}

void testAllocatorRandom()
{
    const int n = 100000;
    Bands x;
    for (size_t b = 0; b < kNumBands; ++b) x[b] = testutil::noise (n, 11 + static_cast<uint32_t> (b), 1.2f);
    std::vector<float> ceiling = testutil::noise (n, 99);
    for (auto& c : ceiling) c = 0.25f + 0.75f * std::abs (c);

    for (const AllocatorTuning& tuning : { AllocatorTuning {}, weights (0.5f, 1.0f, 2.0f, 4.0f) })
    {
        const Bands d = allocate (x, ceiling.data(), tuning);
        checkAllocation (x, ceiling.data(), tuning, d);
        checkAllocation (x, nullptr, tuning, allocate (x, nullptr, tuning));       // no ceiling pointer: 1.0

        // Stateless, so any split into blocks gives the same bits.
        CHECK (allocate (x, ceiling.data(), tuning, kMaxBlock) == d);

        // Samples and ceiling scaled together: the same demands. A power of two scales every
        // intermediate value exactly; any other factor only moves the float rounding of the inputs.
        std::vector<float> c4 = ceiling, c03 = ceiling;
        for (auto& c : c4) c *= 4.0f;
        for (auto& c : c03) c *= 0.3f;
        CHECK (allocate (scaled (x, 4.0f), c4.data(), tuning) == d);
        CHECK_NEAR (maxDifference (allocate (scaled (x, 0.3f), c03.data(), tuning), d), 0.0, 1e-3);
    }
}

void testAllocatorExtremes()
{
    // Silence gives exactly no demand, whatever the ceiling; huge, infinite and not-a-number samples,
    // useless ceilings and useless weights give a finite demand >= 0.
    const Sample inputs[] = { { 0.0f, 0.0f, 0.0f, 0.0f }, { 1e30f, 1e30f, 1e30f, 1e30f }, { kBig, kBig, kBig, kBig },
                              { kBig, -kBig, kBig, 1.0f }, { kInf, 1.0f, 1.0f, 1.0f }, { kInf, -kInf, 1.0f, 1.0f },
                              { kNan, 1.0f, 1.0f, 1.0f }, { 1e-30f, 1e-30f, 0.0f, 0.0f }, { -1e-38f, -1e-38f, -1e-38f, 0.0f } };
    for (const Sample& x : inputs)
        for (float c : { 1.0f, 0.0f, -1.0f, 1e-30f, kNan, kInf })
            for (const AllocatorTuning& tuning : { AllocatorTuning {}, weights (0.0f, -1.0f, kNan, kInf) })
            {
                const Sample d = allocateOne (x, c, tuning);
                for (float v : d) CHECK_MSG (std::isfinite (v) && v >= 0.0f, "demand %g for ceiling %g", static_cast<double> (v), static_cast<double> (c));
                if (x == inputs[0]) CHECK (allZero (d));
            }

    // A weight of zero or below counts as 1e-6. With bands 1, 1, 1, 1 and weights 1e-6, 1, 1, 1 every
    // band is above its share: level = 1 / 3.000001, so band 0 comes down by a factor of 3.000001e6.
    const Sample ones { 1.0f, 1.0f, 1.0f, 1.0f };
    const Sample tiny = allocateOne (ones, 1.0f, weights (1e-6f, 1.0f, 1.0f, 1.0f));
    CHECK (allocateOne (ones, 1.0f, weights (0.0f, 1.0f, 1.0f, 1.0f)) == tiny);
    CHECK (allocateOne (ones, 1.0f, weights (-3.0f, 1.0f, 1.0f, 1.0f)) == tiny);
    CHECK_NEAR (tiny[0], 20.0 * std::log10 (3.000001e6), 1e-3);
    CHECK_NEAR (tiny[1], 20.0 * std::log10 (3.000001), 1e-4);
}

void timeAllocator()
{
    const int n = 1 << 18, repeats = 8;
    Bands x, d;
    const float* in[kNumBands];
    float* out[kNumBands];
    for (size_t b = 0; b < kNumBands; ++b)
    {
        x[b] = testutil::noise (n, 21 + static_cast<uint32_t> (b), 0.6f);
        d[b].assign (static_cast<size_t> (n), 0.0f);
        in[b] = x[b].data(); out[b] = d[b].data();
    }
    const auto start = std::chrono::steady_clock::now();
    for (int r = 0; r < repeats; ++r) BandAllocator::process (in, nullptr, out, n, AllocatorTuning {});
    const double ns = std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count();
    long reduced = 0;
    for (int i = 0; i < n; ++i)
        reduced += (d[0][static_cast<size_t> (i)] + d[1][static_cast<size_t> (i)] + d[2][static_cast<size_t> (i)] + d[3][static_cast<size_t> (i)] > 0.0f) ? 1 : 0;
    std::printf ("BandAllocator: %.1f ns per sample (%.0f %% of the samples over the ceiling)\n",
                 ns / (static_cast<double> (n) * repeats), 100.0 * static_cast<double> (reduced) / n);
}

//======================================================================================================
// TransientDetector

/** Channel 0 is x, channel 1 (if any) the same at half the level. */
std::vector<float> detect (TransientDetector& det, const std::vector<float>& x, int numCh, int maxBlock = 0)
{
    std::vector<float> half = x, w (x.size(), -1.0f);
    for (auto& v : half) v *= 0.5f;

    auto block = [&] (int offset, int count)
    {
        const float* in[kMaxChannels] = { x.data() + offset, half.data() + offset };
        AllocGuard guard;
        det.process (in, numCh, count, w.data() + offset);
        CHECK (guard.count() == 0);
    };

    if (maxBlock > 0) testutil::forRandomBlocks (static_cast<int> (x.size()), maxBlock, 3, block);
    else              block (0, static_cast<int> (x.size()));
    return w;
}

/** A 1 kHz tone at -26 dB that jumps by 20 dB after one second. `steadyBound` is the largest weight
    allowed once the tone has been steady for a while: 0 when ratioLo is clear of a sine's own
    fast/slow ratio (about pi/2, peak over mean magnitude). */
void testDetectorJump (double fs, int numCh, const LinkTuning& tuning, float steadyBound)
{
    const int jump = static_cast<int> (fs), n = static_cast<int> (2.5 * fs), settled = static_cast<int> (0.25 * fs);
    std::vector<float> x = testutil::sine (n, 1000.0, fs, 0.05f);
    for (int i = jump; i < n; ++i) x[static_cast<size_t> (i)] *= 10.0f;

    TransientDetector det;
    det.prepare (fs, tuning);
    const std::vector<float> w = detect (det, x, numCh);

    float lowest = 1.0f, highest = 0.0f, beforeJump = 0.0f, atEnd = 0.0f;
    int firstFull = n;
    for (int i = 0; i < n; ++i)
    {
        const float v = w[static_cast<size_t> (i)];
        lowest = std::min (lowest, v); highest = std::max (highest, v);
        if (i >= jump - settled && i < jump) beforeJump = std::max (beforeJump, v);
        if (i >= n - settled) atEnd = std::max (atEnd, v);
        if (i >= jump && v == 1.0f && firstFull == n) firstFull = i;
    }

    CHECK (lowest == 0.0f && highest == 1.0f);
    CHECK_MSG (beforeJump <= steadyBound, "steady tone: weight %g at %g Hz", static_cast<double> (beforeJump), fs);
    CHECK_MSG (firstFull - jump <= static_cast<int> (0.003 * fs), "full weight %d samples after the jump at %g Hz", firstFull - jump, fs);
    CHECK_MSG (atEnd <= steadyBound, "after the jump: weight %g at %g Hz", static_cast<double> (atEnd), fs);

    // reset() restores the prepared state, and any split into blocks gives the same bits.
    det.reset();
    CHECK (testutil::identical (detect (det, x, numCh, kMaxBlock), w));
}

void testDetectorSilenceAndExtremes()
{
    // All members are floats, so two detectors with equal bytes have equal coefficients and state.
    static_assert (std::is_trivially_copyable_v<TransientDetector>);
    const double fs = 48000.0;
    TransientDetector det, fresh;
    det.prepare (fs, LinkTuning {});
    fresh.prepare (fs, LinkTuning {});

    // Silence: weight exactly 0.
    for (float v : detect (det, std::vector<float> (1000, 0.0f), 2)) CHECK (v == 0.0f);

    // After a loud burst the followers decay through silence to exact zero (1e-30 is 69 slow time
    // constants away, 10.4 s), which leaves the detector as it was after prepare().
    detect (det, testutil::noise (4800, 5), 2);
    CHECK (std::memcmp (&det, &fresh, sizeof (det)) != 0);
    const std::vector<float> tail = detect (det, std::vector<float> (static_cast<size_t> (12.0 * fs), 0.0f), 2);
    CHECK (tail.back() == 0.0f);
    CHECK (std::memcmp (&det, &fresh, sizeof (det)) == 0);

    // Huge, infinite and not-a-number samples: the weight stays a number in 0..1, also afterwards.
    std::vector<float> wild = { 1e30f, kBig, -kBig, kInf, -kInf, kNan, 0.0f, 1.0f };
    wild.resize (48000, 0.25f);
    for (int numCh : { 1, 2 })
    {
        det.reset();
        int bad = 0;
        for (float v : detect (det, wild, numCh)) bad += (v >= 0.0f && v <= 1.0f) ? 0 : 1;
        CHECK_MSG (bad == 0, "%d weights outside 0..1", bad);
    }

    // Degenerate tuning (ratioHi below ratioLo, zero time constants) still gives 0..1.
    LinkTuning odd;
    odd.ratioHi = 1.0f; odd.fastAttackSec = 0.0f; odd.fastReleaseSec = 0.0f; odd.slowSec = 0.0f;
    det.prepare (fs, odd);
    for (float v : detect (det, testutil::noise (4800, 6), 2)) CHECK (v >= 0.0f && v <= 1.0f);
}

//======================================================================================================
// StereoLinker

using Demands = std::array<std::vector<float>, kMaxChannels>;

Demands link (const Demands& d, int numCh, float sustainLink, float transientLink, const float* transientWeight)
{
    Demands out = d;
    float* ptrs[kMaxChannels] = { out[0].data(), out[1].data() };
    AllocGuard guard;
    StereoLinker::process (ptrs, numCh, static_cast<int> (d[0].size()), sustainLink, transientLink, transientWeight);
    CHECK (guard.count() == 0);
    return out;
}

void testLinker()
{
    // Includes equal demands, negative ones (the target is never below 0) and values 1 has to round.
    const Demands d = { std::vector<float> { 0.0f, 2.0f, 6.0f, -1.0f, -3.0f, 4.0f, 0.1f },
                        std::vector<float> { 10.0f, 6.0f, 2.0f, -2.0f, 5.0f, 4.0f, 7.3f } };
    const size_t n = d[0].size();
    const std::vector<float> ones (n, 1.0f), ramp = { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.0f, 0.5f };
    auto largest = [&] (size_t i) { return std::max (0.0f, std::max (d[0][i], d[1][i])); };

    // Fully linked: both channels get exactly max(0, max), whether the 1 comes from the sustain
    // link, from the transient link at weight 1, or from a link above the range.
    for (const Demands& out : { link (d, 2, 1.0f, 1.0f, nullptr), link (d, 2, 0.0f, 1.0f, ones.data()), link (d, 2, 2.0f, 2.0f, nullptr) })
        for (size_t i = 0; i < n; ++i)
            CHECK (out[0][i] == largest (i) && out[1][i] == largest (i));

    // Independent: untouched (also for a link below the range). One channel: untouched at any link.
    CHECK (link (d, 2, 0.0f, 0.0f, nullptr) == d);
    CHECK (link (d, 2, 0.0f, 1.0f, nullptr) == d);          // no weights: weight 0, the sustain link alone
    CHECK (link (d, 2, -1.0f, -1.0f, nullptr) == d);
    CHECK (link (d, 1, 1.0f, 1.0f, ones.data()) == d);

    // Half linked: halfway to the target.
    const Demands half = link (d, 2, 0.5f, 0.5f, nullptr);
    // The weight blends the two link amounts per sample: link = 0.2 + weight * (1.0 - 0.2).
    const Demands blend = link (d, 2, 0.2f, 1.0f, ramp.data());
    for (size_t ch = 0; ch < kMaxChannels; ++ch)
        for (size_t i = 0; i < n; ++i)
        {
            const double v = static_cast<double> (d[ch][i]), m = static_cast<double> (largest (i));
            CHECK_NEAR (half[ch][i], 0.5 * (v + m), 1e-6);
            CHECK_NEAR (blend[ch][i], v + (0.2 + static_cast<double> (ramp[i]) * 0.8) * (m - v), 1e-5);
            CHECK (blend[ch][i] >= d[ch][i]);               // linking never lowers a channel's own demand
        }
}

} // namespace

int main()
{
    testAllocatorHandCases();
    testAllocatorRandom();
    testAllocatorExtremes();

    // Exact-zero checks use a ratioLo that is clear of a sine's own fast/slow ratio; the default
    // (1.5) sits right on it, so there a steady tone is only required to stay close to 0.
    LinkTuning clear;
    clear.ratioLo = 2.0f; clear.ratioHi = 4.0f;
    for (double fs : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        for (int numCh : { 1, 2 })
        {
            testDetectorJump (fs, numCh, clear, 0.0f);
            testDetectorJump (fs, numCh, LinkTuning {}, 0.05f);
        }
    testDetectorSilenceAndExtremes();
    testLinker();

    timeAllocator();
    return testutil::finish ("test_allocator");
}
