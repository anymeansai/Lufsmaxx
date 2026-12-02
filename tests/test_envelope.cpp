// Tests for LookaheadEnvelope and EnvelopeBank (docs/DESIGN.md).
//
// Expected numbers are worked out by hand from the tuning (shapes, latencies, time constants). The
// module's output is only compared with itself where that is the property under test (block-size
// invariance, blend against the candidates it mixes).

#include "TestUtil.h"

#include "lufsmaxx/Envelope.h"

#include <algorithm>
#include <chrono>
#include <limits>

using namespace lufsmaxx;

namespace {

constexpr int kMaxBlock = 512;

/** Sample rates under test, with the bank latency 2 * round (0.004 * fs) of the default family. */
struct Rate { double fs; int bankLatency; };
constexpr Rate kRates[] = { { 44100.0, 352 }, { 96000.0, 768 } };

int toSamples (double seconds, double fs) { return static_cast<int> (std::lround (seconds * fs)); }
int length (const std::vector<float>& x) { return static_cast<int> (x.size()); }

/** Demand as a limiter sees it: silence with isolated spikes, dense bursts and flat plateaus (0..24 dB).
    Some events follow each other without a gap. */
std::vector<float> randomDemand (int n, double fs, uint32_t seed)
{
    std::mt19937 rng (seed);
    const auto uniform = [&rng] (float lo, float hi) { return std::uniform_real_distribution<float> (lo, hi) (rng); };

    std::vector<float> d (static_cast<size_t> (n), 0.0f);
    int pos = toSamples (0.002, fs);

    while (pos < n)
    {
        const auto kind = rng() % 3;                                        // 0 spike, 1 burst, 2 plateau
        const float height = uniform (0.01f, 24.0f);
        const int len = kind == 0 ? 1 : toSamples (kind == 1 ? uniform (0.0005f, 0.02f) : uniform (0.005f, 0.1f), fs);

        for (int i = pos; i < std::min (n, pos + len); ++i)
            d[static_cast<size_t> (i)] = kind == 1 ? uniform (0.0f, height) : height;

        pos += len + (rng() % 4 == 0 ? 0 : toSamples (uniform (0.0f, 0.03f), fs));
    }

    return d;
}

/** A blend index per sample, reaching a little outside [0, K-1] so that the clamp is used too. */
std::vector<float> randomIndex (int n, int numCandidates, uint32_t seed)
{
    std::vector<float> index = testutil::noise (n, seed, 0.5f * static_cast<float> (numCandidates) + 1.0f);
    for (auto& v : index)
        v += 0.5f * static_cast<float> (numCandidates - 1);
    return index;
}

struct BankOutput
{
    std::vector<std::vector<float>> candidate;      // [k][sample]
    std::vector<float> blend;
};

/** Runs a whole signal through the bank, in blocks of kMaxBlock or (blockSeed != 0) of random sizes. */
BankOutput runBank (EnvelopeBank& bank, const std::vector<float>& demand, const std::vector<float>& index, uint32_t blockSeed = 0)
{
    BankOutput out;
    out.candidate.assign (static_cast<size_t> (bank.count()), std::vector<float> (demand.size(), 0.0f));
    out.blend.assign (demand.size(), 0.0f);

    const auto block = [&] (int offset, int n)
    {
        bank.process (demand.data() + offset, n);
        for (int k = 0; k < bank.count(); ++k)
            std::copy_n (bank.candidate (k), n, out.candidate[static_cast<size_t> (k)].begin() + offset);
        bank.blend (index.data() + offset, out.blend.data() + offset, n);
    };

    if (blockSeed != 0)
        testutil::forRandomBlocks (length (demand), kMaxBlock, blockSeed, block);
    else
        for (int offset = 0; offset < length (demand); offset += kMaxBlock)
            block (offset, std::min (kMaxBlock, length (demand) - offset));

    return out;
}

/** Samples where g does not cover the demand of `latency` samples earlier, or is negative or not finite. */
int violations (const std::vector<float>& g, const std::vector<float>& demand, int latency)
{
    int bad = 0;
    for (int n = 0; n < length (g); ++n)
    {
        const float need = n >= latency ? std::max (0.0f, demand[static_cast<size_t> (n - latency)]) : 0.0f;
        const float got = g[static_cast<size_t> (n)];
        if (! (got >= need) || ! std::isfinite (got))
            ++bad;
    }
    return bad;
}

/** First sample that is not zero, or -1. */
int firstNonZero (const std::vector<float>& g)
{
    const auto it = std::find_if (g.begin(), g.end(), [] (float v) { return v != 0.0f; });
    return it == g.end() ? -1 : static_cast<int> (it - g.begin());
}

/** An isolated spike at `at` must be at full height exactly `latency` samples later and nowhere higher,
    and the attack towards it must start one window (2W samples) before that, not earlier. */
void checkSpike (const std::vector<float>& g, int at, float height, int latency, int halfWindow)
{
    CHECK (g[static_cast<size_t> (at + latency)] == height);
    CHECK (*std::max_element (g.begin(), g.end()) == height);
    CHECK_MSG (firstNonZero (g) == at + latency - 2 * halfWindow, "starts at %d, latency %d, W %d", firstNonZero (g) - at, latency, halfWindow);
}

bool allZero (const std::vector<float>& g, int from)
{
    return std::all_of (g.begin() + from, g.end(), [] (float v) { return v == 0.0f; });
}

/** Time constant of an exponential decay read from two samples. */
double timeConstant (const std::vector<float>& g, int n1, int n2, double fs)
{
    return (n2 - n1) / fs / std::log (static_cast<double> (g[static_cast<size_t> (n1)]) / static_cast<double> (g[static_cast<size_t> (n2)]));
}

//======================================================================================================

void checkShape (const EnvelopeShape& s, double hold, double fast, double slow)
{
    CHECK_NEAR (s.holdSec, hold, 1.0e-5 * hold);
    CHECK_NEAR (s.releaseFastSec, fast, 1.0e-5 * fast);
    CHECK_NEAR (s.releaseSlowSec, slow, 1.0e-5 * slow);
}

void testShapeOf()
{
    // Default family, K = 8. By hand: hold = 3e-5 * (0.004 / 3e-5)^((k-1)/6), fast = 0.01 * (k-1)/6
    // (linear, because the minimum is 0), slow = 0.02 * 6^(k/7). Candidate 0 has no hold and no fast release.
    const SpeedFamilyTuning def;
    const double hold[] = { 0.0, 3.0e-5, 6.78074966e-5, 1.53261886e-4, 3.46410162e-4, 7.82973528e-4, 1.76971583e-3, 4.0e-3 };
    const double fast[] = { 0.0, 0.0, 1.66666667e-3, 3.33333333e-3, 5.0e-3, 6.66666667e-3, 8.33333333e-3, 1.0e-2 };
    const double slow[] = { 0.02, 0.0258341668, 0.0333702088, 0.0431045771, 0.0556785418, 0.071920437, 0.0929002284, 0.12 };

    for (int k = 0; k < 8; ++k)
        checkShape (def.shapeOf (k), hold[k], fast[k], slow[k]);

    // The ends are the tuned values themselves, and k outside the family is clamped into it.
    CHECK (def.shapeOf (0).holdSec == 0.0f && def.shapeOf (0).releaseFastSec == 0.0f && def.shapeOf (0).releaseSlowSec == 0.02f);
    CHECK (def.shapeOf (7).holdSec == 0.004f && def.shapeOf (7).releaseFastSec == 0.01f && def.shapeOf (7).releaseSlowSec == 0.12f);
    CHECK (def.shapeOf (1).holdSec == 0.00003f);
    CHECK (def.shapeOf (50).holdSec == 0.004f && def.shapeOf (-3).holdSec == 0.0f);

    // All three graded geometrically (fast minimum > 0), K = 6: each step doubles.
    SpeedFamilyTuning geo;
    geo.count = 6;
    geo.holdMinSec = 0.0001f;        geo.holdMaxSec = 0.0016f;
    geo.releaseFastMinSec = 0.001f;  geo.releaseFastMaxSec = 0.016f;
    geo.releaseSlowMinSec = 0.01f;   geo.releaseSlowMaxSec = 0.32f;
    checkShape (geo.shapeOf (0), 0.0, 0.0, 0.01);
    for (int k = 1; k < 6; ++k)
        checkShape (geo.shapeOf (k), 0.0001 * (1 << (k - 1)), 0.001 * (1 << (k - 1)), 0.01 * (1 << k));

    // K = 2: candidate 1 takes the maxima. The count is clamped to 2..16.
    SpeedFamilyTuning two;
    for (int count : { 2, 1, -4 })
    {
        two.count = count;
        checkShape (two.shapeOf (0), 0.0, 0.0, 0.02);
        checkShape (two.shapeOf (1), 0.004, 0.01, 0.12);

        EnvelopeBank bank;
        bank.prepare (48000.0, two, kMaxBlock);
        CHECK (bank.count() == 2 && bank.latency() == 384);
    }

    SpeedFamilyTuning many;
    many.count = 99;
    checkShape (many.shapeOf (15), 0.004, 0.01, 0.12);
    checkShape (many.shapeOf (1), 3.0e-5, 0.0, 0.02 * std::pow (6.0, 1.0 / 15.0));
    EnvelopeBank bank;
    bank.prepare (48000.0, many, kMaxBlock);
    CHECK (bank.count() == 16 && bank.latency() == 384);
}

/** Brick wall on every candidate and on a blend with a random index; candidate 0 is the delayed demand. */
void testBrickWall (const Rate& rate)
{
    const SpeedFamilyTuning family;
    EnvelopeBank bank;
    bank.prepare (rate.fs, family, kMaxBlock);

    const std::vector<float> demand = randomDemand (toSamples (2.0, rate.fs), rate.fs, 11);
    const BankOutput out = runBank (bank, demand, randomIndex (length (demand), bank.count(), 12));

    for (int k = 0; k < bank.count(); ++k)
        CHECK_MSG (violations (out.candidate[static_cast<size_t> (k)], demand, bank.latency()) == 0, "candidate %d, %.0f Hz", k, rate.fs);

    CHECK_MSG (violations (out.blend, demand, bank.latency()) == 0, "blend, %.0f Hz", rate.fs);

    std::vector<float> delayed (demand.size(), 0.0f);
    std::copy (demand.begin(), demand.end() - bank.latency(), delayed.begin() + bank.latency());
    CHECK_MSG (testutil::identical (out.candidate[0], delayed), "candidate 0 is not the delayed demand, %.0f Hz", rate.fs);

    // A long window with an instant release: the released curve drops straight onto each plateau, so
    // only the rounding of the smoother stands between the output and the demand it must cover.
    LookaheadEnvelope env;
    env.prepare (rate.fs, EnvelopeShape { 0.004f, 0.0f, 0.0f }, family.activity);
    std::vector<float> g (demand.size());
    env.process (demand.data(), g.data(), length (demand));
    CHECK_MSG (violations (g, demand, env.latency()) == 0, "single envelope, %.0f Hz", rate.fs);
}

/** latency() is where an isolated spike arrives at full height, for the bank and for a single envelope.
    (The sample at which the curve first equals the height is no measure: one sample earlier a long
    window lacks only an edge weight of about 1e-8, which a float cannot tell from the full height.) */
void testSpikeAndLatency (const Rate& rate)
{
    const int at = 1000;
    const float height = 7.3f;
    std::vector<float> demand (static_cast<size_t> (at + toSamples (0.1, rate.fs)), 0.0f);
    demand[static_cast<size_t> (at)] = height;

    EnvelopeBank bank;
    bank.prepare (rate.fs, SpeedFamilyTuning {}, kMaxBlock);
    CHECK (bank.count() == 8);
    CHECK (bank.latency() == rate.bankLatency);
    CHECK (rate.bankLatency == 2 * toSamples (0.004, rate.fs));

    const SpeedFamilyTuning family;
    const BankOutput out = runBank (bank, demand, std::vector<float> (demand.size(), 0.0f));

    for (int k = 0; k < bank.count(); ++k)
        checkSpike (out.candidate[static_cast<size_t> (k)], at, height, rate.bankLatency,
                    toSamples (static_cast<double> (family.shapeOf (k).holdSec), rate.fs));

    // Single envelope: 2W on its own (W = round (0.002 * fs): 88 and 192), the alignment when one is
    // given, and never less than 2W.
    const int w = toSamples (0.002, rate.fs);

    for (int align : { -1, 2 * w, 2 * w + 345, w })
    {
        LookaheadEnvelope env;
        env.prepare (rate.fs, EnvelopeShape { 0.002f, 0.005f, 0.05f }, ActivityTuning {}, align);
        CHECK (env.latency() == std::max (align, 2 * w));

        std::vector<float> g (demand.size());
        env.process (demand.data(), g.data(), length (demand));
        checkSpike (g, at, height, env.latency(), w);
    }
}

/** Slow release while limiting is sustained, fast release after an isolated spike. */
void testRelease (const Rate& rate)
{
    // A hold of 0.5 ms keeps a spike for 1 ms, short against the 40 ms the activity needs to rise.
    const double fastSec = 0.01, slowSec = 0.1;
    LookaheadEnvelope env;
    env.prepare (rate.fs, EnvelopeShape { 0.0005f, 0.01f, 0.1f }, ActivityTuning {});
    const int lat = env.latency();

    // One second at 12 dB, then the demand stays just above the activity floor: limiting goes on, so
    // the activity stays at 1 and the curve comes down with the slow time constant. Measured over one
    // time constant, starting once the smoothing window lies wholly inside the decay.
    const int plateau = toSamples (1.0, rate.fs);
    std::vector<float> demand (static_cast<size_t> (plateau + toSamples (0.5, rate.fs)), 0.01f);
    std::fill_n (demand.begin(), plateau, 12.0f);
    std::vector<float> g (demand.size());
    env.process (demand.data(), g.data(), length (demand));

    int n1 = plateau + 2 * lat + toSamples (0.01, rate.fs);
    const double slowMeasured = timeConstant (g, n1, n1 + toSamples (slowSec, rate.fs), rate.fs);
    CHECK (g[static_cast<size_t> (plateau + lat - 1)] == 12.0f);
    CHECK_NEAR (slowMeasured, slowSec, 0.01 * slowSec);

    // An isolated spike leaves the activity near 0 (about 0.025 here), so the release is the fast one.
    env.reset();
    const int at = 100;
    std::fill (demand.begin(), demand.end(), 0.0f);
    demand[static_cast<size_t> (at)] = 12.0f;
    env.process (demand.data(), g.data(), length (demand));

    n1 = at + 2 * lat + toSamples (0.001, rate.fs);
    const double fastMeasured = timeConstant (g, n1, n1 + toSamples (fastSec, rate.fs), rate.fs);
    CHECK_NEAR (fastMeasured, fastSec, 0.05 * fastSec);

    std::printf ("release at %.0f Hz: slow %.3f ms (tuned %.0f), fast %.3f ms (tuned %.0f)\n",
                 rate.fs, 1000.0 * slowMeasured, 1000.0 * slowSec, 1000.0 * fastMeasured, 1000.0 * fastSec);
}

/** blend() at integer, fractional, out-of-range and per-sample indices, against the candidates it mixes. */
void testBlend (const Rate& rate)
{
    const int n = 8192;
    EnvelopeBank bank;
    bank.prepare (rate.fs, SpeedFamilyTuning {}, n);
    const std::vector<float> demand = randomDemand (n, rate.fs, 21);
    bank.process (demand.data(), n);

    const int last = bank.count() - 1;
    std::vector<float> index (static_cast<size_t> (n)), g (static_cast<size_t> (n));

    // Largest distance between the blend for this index and the documented formula.
    const auto error = [&]
    {
        bank.blend (index.data(), g.data(), n);
        double worst = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double f = std::clamp (static_cast<double> (index[static_cast<size_t> (i)]), 0.0, static_cast<double> (last));
            const int lower = std::min (static_cast<int> (f), last - 1);
            const double lo = bank.candidate (lower)[i], hi = bank.candidate (lower + 1)[i];
            worst = std::max (worst, std::abs (g[static_cast<size_t> (i)] - (lo + (hi - lo) * (f - lower))));
        }
        return worst;
    };

    // Whole numbers give the candidate itself, bit for bit. Outside the range the nearest end is used,
    // and an index that is not a number gives candidate 0.
    const auto isCandidate = [&] (float value, int k)
    {
        std::fill (index.begin(), index.end(), value);
        bank.blend (index.data(), g.data(), n);
        return std::equal (g.begin(), g.end(), bank.candidate (k));
    };

    for (int k = 0; k <= last; ++k)
        CHECK_MSG (isCandidate (static_cast<float> (k), k), "index %d", k);

    CHECK (isCandidate (-2.5f, 0));
    CHECK (isCandidate (static_cast<float> (last) + 3.0f, last));
    CHECK (isCandidate (std::numeric_limits<float>::quiet_NaN(), 0));
    CHECK (*std::max_element (bank.candidate (last), bank.candidate (last) + n) > 1.0f);      // the block is not trivial

    // Fractions: fixed ones, and a ramp across the whole family. 24 dB at float precision is 2e-6.
    for (float f : { 0.5f, 2.25f, static_cast<float> (last) - 0.75f })
    {
        std::fill (index.begin(), index.end(), f);
        CHECK_MSG (error() < 1.0e-5, "index %g", static_cast<double> (f));
    }

    for (int i = 0; i < n; ++i)
        index[static_cast<size_t> (i)] = static_cast<float> (last) * static_cast<float> (i) / static_cast<float> (n - 1);
    CHECK (error() < 1.0e-5);
}

/** Any split into blocks gives the same bits, for the bank (after reset()) and for one envelope in place. */
void testBlockInvariance (const Rate& rate)
{
    const std::vector<float> demand = randomDemand (toSamples (1.0, rate.fs), rate.fs, 31);

    EnvelopeBank bank;
    bank.prepare (rate.fs, SpeedFamilyTuning {}, kMaxBlock);
    const std::vector<float> index = randomIndex (length (demand), bank.count(), 32);
    const BankOutput whole = runBank (bank, demand, index);
    bank.reset();
    const BankOutput split = runBank (bank, demand, index, 33);

    for (int k = 0; k < bank.count(); ++k)
        CHECK_MSG (testutil::identical (whole.candidate[static_cast<size_t> (k)], split.candidate[static_cast<size_t> (k)]), "candidate %d", k);
    CHECK (testutil::identical (whole.blend, split.blend));

    LookaheadEnvelope env;
    env.prepare (rate.fs, EnvelopeShape { 0.003f, 0.004f, 0.09f }, ActivityTuning {}, toSamples (0.01, rate.fs));
    std::vector<float> once (demand.size());
    env.process (demand.data(), once.data(), length (demand));

    env.reset();
    std::vector<float> inPlace = demand;
    testutil::forRandomBlocks (length (demand), kMaxBlock, 34, [&] (int offset, int n) { env.process (inPlace.data() + offset, inPlace.data() + offset, n); });
    CHECK (testutil::identical (once, inPlace));
}

void testNoAllocation (const Rate& rate)
{
    const std::vector<float> demand = randomDemand (16 * kMaxBlock, rate.fs, 41);
    const std::vector<float> index = randomIndex (kMaxBlock, 8, 42);
    std::vector<float> g (static_cast<size_t> (kMaxBlock));

    EnvelopeBank bank;
    bank.prepare (rate.fs, SpeedFamilyTuning {}, kMaxBlock);
    LookaheadEnvelope env;
    env.prepare (rate.fs, EnvelopeShape {}, ActivityTuning {}, toSamples (0.01, rate.fs));

    long allocations = 0;
    float sum = 0.0f;
    {
        testutil::AllocGuard guard;
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int offset = 0; offset < length (demand); offset += kMaxBlock)
            {
                bank.process (demand.data() + offset, kMaxBlock);
                bank.blend (index.data(), g.data(), kMaxBlock);
                sum += g[0] + bank.candidate (3)[0];
                env.process (demand.data() + offset, g.data(), kMaxBlock);
            }
            bank.reset();
            env.reset();
        }
        allocations = guard.count();
    }
    CHECK (allocations == 0);
    CHECK (std::isfinite (sum));
}

/** Exact silence for silence, tails that end in exact zero, and nothing that is not a number for absurd input. */
void testSilenceAndExtremes (const Rate& rate)
{
    EnvelopeBank bank;
    bank.prepare (rate.fs, SpeedFamilyTuning {}, kMaxBlock);
    const int lat = bank.latency();

    const auto allCandidatesZero = [] (const BankOutput& out, int from)
    {
        bool zero = allZero (out.blend, from);
        for (const auto& c : out.candidate)
            zero = zero && allZero (c, from);
        return zero;
    };

    // Silence, and a demand below the flush threshold, from a fresh state.
    std::vector<float> demand (static_cast<size_t> (toSamples (0.2, rate.fs)), 0.0f);
    const std::vector<float> index = randomIndex (toSamples (4.0, rate.fs), bank.count(), 51);
    CHECK (allCandidatesZero (runBank (bank, demand, index), 0));
    std::fill (demand.begin(), demand.end(), 1.0e-35f);
    CHECK (allCandidatesZero (runBank (bank, demand, index), 0));

    // Half a second at 24 dB, then silence: every tail has ended in exact zero well within 2 s.
    const int loud = toSamples (0.5, rate.fs);
    demand.assign (static_cast<size_t> (loud + toSamples (2.5, rate.fs)), 0.0f);
    std::fill_n (demand.begin(), loud, 24.0f);
    BankOutput out = runBank (bank, demand, index);
    CHECK (out.candidate.back()[static_cast<size_t> (loud + lat - 1)] == 24.0f);
    CHECK (allCandidatesZero (out, loud + toSamples (2.0, rate.fs)));

    // Absurd demands. What is not finite counts as no demand and must not hide the real demand next
    // to it; everything else above the flush threshold is still covered. The output stays finite and
    // never goes negative.
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float absurd[] = { 1.0e30f, nan, 5.0f, inf, 3.0f, -inf, std::numeric_limits<float>::max(), -40.0f, 1.0e-35f, nan, 9.0f };

    bank.reset();
    const int gap = toSamples (0.003, rate.fs);
    demand.assign (static_cast<size_t> (toSamples (4.0, rate.fs)), 0.0f);
    std::vector<float> finite = demand;
    int pos = 100;
    for (float v : absurd)
    {
        // Each value once as a short run and once as a single sample right behind it.
        for (int i = 0; i < gap; ++i)
            demand[static_cast<size_t> (pos + i)] = v;
        demand[static_cast<size_t> (pos + gap + 1)] = v;
        demand[static_cast<size_t> (pos + gap + 2)] = 2.0f;
        pos += 3 * gap;
    }
    for (size_t i = 0; i < demand.size(); ++i)
        finite[i] = std::isfinite (demand[i]) && demand[i] >= 1.0e-30f ? demand[i] : 0.0f;

    out = runBank (bank, demand, index);
    for (int k = 0; k < bank.count(); ++k)
        CHECK_MSG (violations (out.candidate[static_cast<size_t> (k)], finite, lat) == 0, "candidate %d, %.0f Hz", k, rate.fs);
    CHECK (violations (out.blend, finite, lat) == 0);
    CHECK (allCandidatesZero (out, toSamples (3.5, rate.fs)));
}

/** One line: cost of the default bank. */
void printTiming()
{
    const double fs = 48000.0;
    EnvelopeBank bank;
    bank.prepare (fs, SpeedFamilyTuning {}, kMaxBlock);
    const std::vector<float> demand = randomDemand (toSamples (5.0, fs), fs, 61);

    float sum = 0.0f;
    const auto start = std::chrono::steady_clock::now();
    for (int offset = 0; offset + kMaxBlock <= length (demand); offset += kMaxBlock)
    {
        bank.process (demand.data() + offset, kMaxBlock);
        sum += bank.candidate (bank.count() - 1)[0];
    }
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();

    std::printf ("timing: bank of %d at 48 kHz, %.1f ns per sample, %.0f x real time (checksum %g)\n",
                 bank.count(), 1.0e9 * seconds / length (demand), 5.0 / seconds, static_cast<double> (sum));
}

} // namespace

int main()
{
    testShapeOf();

    for (const Rate& rate : kRates)
    {
        testBrickWall (rate);
        testSpikeAndLatency (rate);
        testRelease (rate);
        testBlend (rate);
        testBlockInvariance (rate);
        testNoAllocation (rate);
        testSilenceAndExtremes (rate);
    }

    printTiming();
    return testutil::finish ("test_envelope");
}
