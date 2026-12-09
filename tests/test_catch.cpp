// Tests for TruePeakDetector and CatchLimiter.
//
// True-peak expectations come from a reference interpolator in this file: a windowed sinc in double
// precision, 64 input samples either side, long enough to stand for the ideal reconstruction of
// anything up to 20 kHz at 44.1 kHz. The test material is band-limited to 20 kHz, the audio band.
//
// The default detector filter (12 taps per phase) is accurate over the audio band from 88.2 kHz up;
// at 44.1 kHz its transition band starts near 13 kHz. The accuracy tests therefore run the default
// filter at 96 kHz and a 32-tap filter at 44.1 kHz.

#include "TestUtil.h"

#include "lufsmaxx/CatchLimiter.h"
#include "lufsmaxx/util/Window.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>

using namespace lufsmaxx;
using testutil::AllocGuard;

namespace {

constexpr double kPiRef = 3.14159265358979323846;
constexpr int kMaxBlock = 512;
constexpr double kAudioBandHz = 20000.0;

using Audio = std::vector<std::vector<float>>;      // [channel][sample]

int numSamples (const Audio& a) { return a.empty() ? 0 : static_cast<int> (a.front().size()); }
int toSamples (double seconds, double fs) { return static_cast<int> (std::lround (seconds * fs)); }
double dbOf (double lin) { return testutil::toDb (lin); }

Audio zeros (int n, int numCh) { return Audio (static_cast<size_t> (numCh), std::vector<float> (static_cast<size_t> (n), 0.0f)); }

/** Latency of the default tuning: taps/2 for the detector plus 2 * round (1 ms * fs) for the envelope. */
struct Rate { double fs; int latency; };
constexpr Rate kRates[] = { { 44100.0, 32 + 88 }, { 48000.0, 32 + 96 }, { 96000.0, 32 + 192 }, { 192000.0, 32 + 384 } };

TruePeakTuning longFilter() { TruePeakTuning t; t.tapsPerPhase = 32; return t; }

/** A detector filter and the rate at which it covers the audio band. */
struct TpCase { const char* name; double fs; TruePeakTuning tuning; };
const TpCase kTpCases[] = { { "default filter at 96 kHz", 96000.0, TruePeakTuning {} },
                            { "32 taps per phase at 44.1 kHz", 44100.0, longFilter() } };

CatchLimiter makeLimiter (double fs, int numCh, bool truePeak, const TruePeakTuning& tp = {}, int maxBlock = kMaxBlock)
{
    CatchTuning tuning;
    tuning.truePeak = tp;
    CatchLimiter lim;
    lim.prepare (fs, numCh, maxBlock, tuning);
    lim.setTruePeak (truePeak);
    return lim;
}

void processAt (CatchLimiter& lim, Audio& a, int offset, int n)
{
    float* ptrs[kMaxChannels] = { nullptr, nullptr };
    for (size_t ch = 0; ch < a.size(); ++ch)
        ptrs[ch] = a[ch].data() + offset;
    lim.process (ptrs, n);
}

/** Random block sizes up to maxBlock (which may exceed the prepared size); allocations go to *allocs. */
Audio runRandom (CatchLimiter& lim, const Audio& in, int maxBlock, uint32_t seed, long* allocs = nullptr)
{
    Audio out = in;
    testutil::forRandomBlocks (numSamples (in), maxBlock, seed, [&] (int offset, int n)
    {
        AllocGuard guard;
        processAt (lim, out, offset, n);
        if (allocs != nullptr)
            *allocs += guard.count();
    });
    return out;
}

Audio delayed (const Audio& in, int delay)
{
    Audio out = zeros (numSamples (in), static_cast<int> (in.size()));
    for (size_t ch = 0; ch < in.size(); ++ch)
        for (int i = delay; i < numSamples (in); ++i)
            out[ch][i] = in[ch][i - delay];
    return out;
}

/** Bit for bit, so that -0 and 0 differ. */
bool sameBits (const Audio& a, const Audio& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t ch = 0; ch < a.size(); ++ch)
        if (a[ch].size() != b[ch].size() || std::memcmp (a[ch].data(), b[ch].data(), a[ch].size() * sizeof (float)) != 0)
            return false;
    return true;
}

double maxAbs (const Audio& a)
{
    double m = 0.0;
    for (const auto& ch : a)
        m = std::max (m, testutil::maxAbs (ch));
    return m;
}

//======================================================================================================
// Reference interpolation and test material

/** Values at k + q/factor from a Kaiser-windowed sinc (beta 10) over 2 * kHalf input samples, in double. */
class Interpolator
{
public:
    static constexpr int kHalf = 64;

    explicit Interpolator (int factor) : factor_ (factor), c_ (static_cast<size_t> (factor * 2 * kHalf))
    {
        const double beta = 10.0, norm = besselI0 (beta);
        for (int q = 0; q < factor; ++q)
            for (int j = 0; j < 2 * kHalf; ++j)
            {
                const double t = static_cast<double> (q) / factor - (j - kHalf + 1);    // distance from tap j
                const double r = t / kHalf;
                const double window = std::abs (r) < 1.0 ? besselI0 (beta * std::sqrt (1.0 - r * r)) / norm : 0.0;
                c_[static_cast<size_t> (q * 2 * kHalf + j)] = (t == 0.0 ? 1.0 : std::sin (kPiRef * t) / (kPiRef * t)) * window;
            }
    }

    /** Largest magnitude over [k, k+1], both samples included. Samples outside x count as 0. */
    double intervalPeak (const std::vector<float>& x, int k) const
    {
        const int n = static_cast<int> (x.size());
        double m = std::max (std::abs (static_cast<double> (x[k])), k + 1 < n ? std::abs (static_cast<double> (x[k + 1])) : 0.0);
        for (int q = 1; q < factor_; ++q)
        {
            double acc = 0.0;
            for (int j = 0; j < 2 * kHalf; ++j)
            {
                const int i = k - kHalf + 1 + j;
                if (i >= 0 && i < n)
                    acc += c_[static_cast<size_t> (q * 2 * kHalf + j)] * x[i];
            }
            m = std::max (m, std::abs (acc));
        }
        return m;
    }

private:
    int factor_;
    std::vector<double> c_;
};

/** Uniform white noise low-passed at 20 kHz (windowed sinc, 257 taps), scaled to a sample peak of `peak`,
    with a 10 ms raised-cosine fade-in so that the onset stays inside the band as well. */
std::vector<float> bandNoise (int n, double fs, uint32_t seed, double peak)
{
    constexpr int half = 128;
    const double cut = kAudioBandHz / fs, beta = 10.0, norm = besselI0 (beta);
    std::vector<double> h (2 * half + 1);
    for (int k = -half; k <= half; ++k)
        h[static_cast<size_t> (k + half)] = (k == 0 ? 2.0 * cut : std::sin (2.0 * kPiRef * cut * k) / (kPiRef * k))
                                          * besselI0 (beta * std::sqrt (1.0 - (k / double (half)) * (k / double (half)))) / norm;

    const std::vector<float> white = testutil::noise (n + 2 * half, seed);
    std::vector<double> y (static_cast<size_t> (n));
    double largest = 0.0;
    const int fade = toSamples (0.01, fs);
    for (int i = 0; i < n; ++i)
    {
        double acc = 0.0;
        for (int k = 0; k <= 2 * half; ++k)
            acc += h[static_cast<size_t> (k)] * white[static_cast<size_t> (i + k)];
        y[i] = acc * (i < fade ? 0.5 - 0.5 * std::cos (kPiRef * i / fade) : 1.0);
        largest = std::max (largest, std::abs (y[i]));
    }

    std::vector<float> x (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        x[i] = static_cast<float> (peak * y[i] / largest);
    return x;
}

/** Noise segments of random length at random levels from -20 to +24 dBFS, some of them silent. */
Audio hotProgramme (int n, int numCh, uint32_t seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    std::uniform_real_distribution<double> unit (0.0, 1.0);
    Audio a = zeros (n, numCh);
    for (int pos = 0; pos < n;)
    {
        const int length = std::min (n - pos, 1 + static_cast<int> (3000.0 * unit (rng)));
        const float amp = unit (rng) < 0.1 ? 0.0f : static_cast<float> (std::pow (10.0, (-20.0 + 44.0 * unit (rng)) / 20.0));
        for (int i = pos; i < pos + length; ++i)
            for (auto& ch : a)
                ch[i] = amp * uni (rng);
        pos += length;
    }
    return a;
}

//======================================================================================================
// TruePeakDetector

std::vector<float> detect (const TruePeakTuning& tuning, const std::vector<float>& x)
{
    TruePeakDetector d;
    d.prepare (48000.0, tuning);
    std::vector<float> peak (x.size());
    d.process (x.data(), peak.data(), static_cast<int> (x.size()));
    return peak;
}

double largestFrom (const std::vector<float>& x, int from)
{
    return static_cast<double> (*std::max_element (x.begin() + from, x.end()));
}

void testDetectorQuarterRate()
{
    // A sine at fs/4, 45 degrees off the samples: every sample sits at 0.7071 (-3.01 dBFS) and the
    // peaks of the 0 dBFS waveform fall half-way between them.
    const int n = 4000;
    std::vector<float> x (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        x[i] = static_cast<float> (std::sin (0.5 * kPiRef * i + 0.25 * kPiRef));

    CHECK_NEAR (dbOf (testutil::maxAbs (x)), -3.0103, 0.001);
    const double est = dbOf (largestFrom (detect (TruePeakTuning {}, x), 100));
    CHECK_MSG (est >= -0.3 && est <= 0.05, "fs/4 sine reads %.3f dBTP", est);
}

void testDetectorFullScaleSine()
{
    for (double fs : { 44100.0, 48000.0, 96000.0 })
    {
        const std::vector<float> x = testutil::sine (toSamples (0.2, fs), 1000.0, fs);
        const double est = dbOf (largestFrom (detect (TruePeakTuning {}, x), 100));
        CHECK_MSG (std::abs (est) <= 0.05, "fs %g: 1 kHz at 0 dBFS reads %.4f dBTP", fs, est);
    }
}

void testDetectorNoise()
{
    const Interpolator ref16 (16);
    for (const TpCase& c : kTpCases)
    {
        const int n = 2048, edge = 100;
        double worstBelow = 0.0, worstAbove = -100.0;
        for (uint32_t seg = 0; seg < 16; ++seg)
        {
            const std::vector<float> x = bandNoise (n, c.fs, 40 + seg, 1.0);
            TruePeakDetector d;
            d.prepare (c.fs, c.tuning);
            std::vector<float> est (static_cast<size_t> (n));
            d.process (x.data(), est.data(), n);

            // est[i] describes the interval from x[i-L-1] to x[i-L].
            const int lat = d.latency();
            double estMax = 0.0, refMax = 0.0;
            for (int k = edge; k < n - edge; ++k)
            {
                estMax = std::max (estMax, static_cast<double> (est[k + lat + 1]));
                refMax = std::max (refMax, ref16.intervalPeak (x, k));
            }
            worstBelow = std::max (worstBelow, dbOf (refMax) - dbOf (estMax));
            worstAbove = std::max (worstAbove, dbOf (estMax) - dbOf (refMax));
        }
        CHECK_MSG (worstBelow <= 0.5, "%s: up to %.3f dB below the 16x true peak", c.name, worstBelow);
        CHECK_MSG (worstAbove <= 0.05, "%s: up to %.3f dB above the 16x true peak", c.name, worstAbove);
    }
}

void testDetectorLatencyAndBound()
{
    for (int oversample : { 2, 4, 8 })
        for (int taps : { 8, 12, 32 })
        {
            TruePeakTuning t;
            t.oversample = oversample;
            t.tapsPerPhase = taps;
            TruePeakDetector d;
            d.prepare (44100.0, t);
            const int L = d.latency();
            CHECK_MSG (L == taps / 2, "O %d, %d taps: latency %d", oversample, taps, L);

            // An impulse comes out exactly, L samples late, and nothing else reaches its height.
            std::vector<float> x (200, 0.0f), est (200);
            x[50] = -0.75f;
            d.process (x.data(), est.data(), 200);
            bool onlyThere = est[50 + L] == 0.75f;
            for (int i = 0; i < 200; ++i)
                onlyThere = onlyThere && (i == 50 + L || est[i] < 0.75f);
            CHECK_MSG (onlyThere, "O %d, %d taps: impulse not at its latency", oversample, taps);

            // Never below the sample it describes, on full-band noise and in random blocks; the same
            // output whatever the blocks.
            const std::vector<float> noise = testutil::noise (5000, 7u + static_cast<uint32_t> (taps));
            d.reset();
            std::vector<float> whole (noise.size()), parts (noise.size());
            d.process (noise.data(), whole.data(), 5000);
            d.reset();
            testutil::forRandomBlocks (5000, 300, 9, [&] (int off, int n) { d.process (noise.data() + off, parts.data() + off, n); });
            bool bounded = true;
            for (int i = L; i < 5000; ++i)
                bounded = bounded && whole[i] >= std::abs (noise[i - L]);
            CHECK_MSG (bounded, "O %d, %d taps: estimate below the sample", oversample, taps);
            CHECK (testutil::identical (whole, parts));
        }
}

//======================================================================================================
// CatchLimiter

void testOutputBound()
{
    for (double fs : { 44100.0, 96000.0 })
        for (int numCh : { 1, 2 })
            for (bool tp : { false, true })
            {
                const int n = toSamples (1.0, fs);
                std::vector<Audio> signals { hotProgramme (n, numCh, 11) };
                Audio sines = zeros (n, numCh), spikes = zeros (n, numCh);
                for (int ch = 0; ch < numCh; ++ch)
                {
                    sines[ch] = testutil::sine (n, ch == 0 ? 1000.0 : 15000.0, fs, 4.0f, 0.3 * ch);
                    for (int i = 100; i < n; i += 500)
                    {
                        spikes[ch][i] = ch == 0 ? 16.0f : -16.0f;    // +24 dBFS
                        spikes[ch][i + 1] = (i % 1000) == 100 ? -16.0f : 0.0f;
                    }
                }
                signals.push_back (sines);
                signals.push_back (spikes);

                for (const Audio& in : signals)
                {
                    CatchLimiter lim = makeLimiter (fs, numCh, tp);
                    const double peak = maxAbs (runRandom (lim, in, kMaxBlock, 12));
                    CHECK_MSG (peak <= 1.0, "fs %g, %d ch, TP %d: output reaches %.9g", fs, numCh, tp ? 1 : 0, peak);
                }
            }
}

void testBelowCeilingIsDelay()
{
    for (double fs : { 44100.0, 96000.0 })
        for (int numCh : { 1, 2 })
        {
            const int n = toSamples (0.3, fs);
            const int lat = makeLimiter (fs, numCh, false).latency();

            // Sample peak mode: anything up to exactly 1.0 passes, -0 and denormals included.
            Audio full = zeros (n, numCh);
            for (int ch = 0; ch < numCh; ++ch)
            {
                full[ch] = testutil::noise (n, 20u + static_cast<uint32_t> (ch));
                full[ch][100] = 1.0f;  full[ch][101] = -1.0f;  full[ch][102] = -0.0f;  full[ch][103] = 1.0e-42f;
            }
            CatchLimiter off = makeLimiter (fs, numCh, false);
            CHECK_MSG (sameBits (runRandom (off, full, kMaxBlock, 21), delayed (full, lat)), "fs %g, %d ch: TP off changes material below the ceiling", fs, numCh);
            CHECK (off.lastReductionDb() == 0.0f);

            // True Peak mode: noise at -12 dBFS has no inter-sample peak anywhere near the ceiling.
            Audio quiet = full;
            for (auto& ch : quiet)
                for (float& v : ch)
                    v *= 0.25f;
            CatchLimiter on = makeLimiter (fs, numCh, true);
            CHECK_MSG (sameBits (runRandom (on, quiet, kMaxBlock, 22), delayed (quiet, lat)), "fs %g, %d ch: TP on changes quiet material", fs, numCh);
            CHECK (on.lastReductionDb() == 0.0f);
        }
}

void testTruePeakOutput()
{
    const Interpolator ref4 (4);
    for (const TpCase& c : kTpCases)
    {
        const int n = toSamples (0.15, c.fs);
        std::vector<std::pair<std::string, Audio>> signals;
        signals.push_back ({ "hot noise", Audio { bandNoise (n, c.fs, 50, 4.0), bandNoise (n, c.fs, 51, 3.0) } });
        for (double f : { 997.0, 5000.0, 10000.0, 15000.0, 18000.0, 20000.0 })
        {
            Audio s { testutil::sine (n, f, c.fs, 2.0f, 0.3), testutil::sine (n, f, c.fs, 1.5f, 1.1) };
            for (auto& ch : s)
                for (int i = 0; i < toSamples (0.01, c.fs); ++i)
                    ch[i] *= static_cast<float> (0.5 - 0.5 * std::cos (kPiRef * i / toSamples (0.01, c.fs)));
            signals.push_back ({ std::to_string (static_cast<int> (f)) + " Hz", s });
        }

        for (bool tp : { true, false })
            for (const auto& [name, in] : signals)
            {
                if (! tp && name != "hot noise")
                    continue;
                CatchLimiter lim = makeLimiter (c.fs, 2, tp, c.tuning);
                const Audio out = runRandom (lim, in, kMaxBlock, 52);
                double peak = 0.0;
                for (const auto& ch : out)
                    for (int k = 0; k < n - Interpolator::kHalf; ++k)     // the cut-off end is not part of the signal
                        peak = std::max (peak, ref4.intervalPeak (ch, k));

                if (tp)
                    CHECK_MSG (dbOf (peak) <= 0.2, "%s, %s: output reaches %.3f dBTP", c.name, name.c_str(), dbOf (peak));
                else    // the check above can fail: without True Peak the noise goes well over
                    CHECK_MSG (dbOf (peak) > 0.5, "%s: sample-peak mode only reaches %.3f dBTP", c.name, dbOf (peak));
            }
    }
}

void testBrickWall()
{
    // Channel 1 carries a small constant, so out1 / probe is the gain every sample received.
    const float probe = 1.0e-3f;
    for (double fs : { 44100.0, 96000.0 })
        for (bool tp : { false, true })
        {
            const int n = toSamples (0.2, fs);
            Audio in = zeros (n, 2);
            std::fill (in[1].begin(), in[1].end(), probe);
            const int overs[] = { toSamples (0.05, fs), toSamples (0.12, fs) };
            in[0][overs[0]] = 4.0f;      // +12 dBFS
            in[0][overs[1]] = -1.5f;

            CatchLimiter lim = makeLimiter (fs, 2, tp);
            const int lat = lim.latency();
            Audio out = in;
            int wrongMeter = 0;
            for (int i = 0; i < n; ++i)
            {
                processAt (lim, out, i, 1);
                const double grDb = i >= lat ? -dbOf (out[1][i] / static_cast<double> (probe)) : 0.0;
                if (! (std::abs (static_cast<double> (lim.lastReductionDb()) - grDb) <= 1e-4))
                    ++wrongMeter;
            }
            CHECK_MSG (wrongMeter == 0, "fs %g: lastReductionDb() disagrees with the applied gain at %d samples", fs, wrongMeter);

            for (int at : overs)
            {
                const double gain = out[1][at + lat] / static_cast<double> (probe);
                const double reduced = std::abs (in[0][at]) * gain;      // the over after the gain, before the clip
                const double target = tp ? std::pow (10.0, -0.05 / 20.0) : 1.0;
                CHECK_MSG (reduced <= target * (1.0 + 2e-6) && reduced >= target * (1.0 - 1e-4),
                           "fs %g, TP %d: over at %d leaves the gain at %.7f of the ceiling", fs, tp ? 1 : 0, at, reduced);
            }
        }
}

void testLatency()
{
    for (const Rate& rate : kRates)
        for (int numCh : { 1, 2 })
        {
            CatchLimiter lim = makeLimiter (rate.fs, numCh, false);
            CHECK_MSG (lim.latency() == rate.latency, "fs %g: latency %d, expected %d", rate.fs, lim.latency(), rate.latency);
            lim.setTruePeak (true);
            CHECK (lim.latency() == rate.latency);

            for (bool tp : { false, true })
                for (float height : { 0.5f, 4.0f })
                {
                    Audio in = zeros (rate.latency + 400, numCh);
                    for (auto& ch : in)
                        ch[100] = height;
                    CatchLimiter l = makeLimiter (rate.fs, numCh, tp);
                    const Audio out = runRandom (l, in, kMaxBlock, 30);
                    bool onlyThere = true;
                    for (const auto& ch : out)
                        for (int i = 0; i < numSamples (out); ++i)
                            onlyThere = onlyThere && ((ch[i] != 0.0f) == (i == 100 + rate.latency));
                    CHECK_MSG (onlyThere, "fs %g, TP %d, height %g: impulse not at latency()", rate.fs, tp ? 1 : 0, static_cast<double> (height));
                    if (height < 1.0f)
                        CHECK (sameBits (out, delayed (in, rate.latency)));
                }
        }
}

void testBlockSizeInvariance()
{
    for (double fs : { 44100.0, 96000.0 })
        for (int numCh : { 1, 2 })
        {
            const Audio in = hotProgramme (toSamples (0.5, fs), numCh, 60);
            const int segment = toSamples (0.07, fs);   // True Peak switches at every segment boundary

            // mode 0: blocks of kMaxBlock, 1: single samples, otherwise random blocks up to `mode` samples.
            const auto run = [&] (int mode, uint32_t seed)
            {
                CatchLimiter lim = makeLimiter (fs, numCh, false);
                Audio out = in;
                for (int begin = 0, s = 0; begin < numSamples (in); begin += segment, ++s)
                {
                    lim.setTruePeak (s % 2 == 1);
                    const int len = std::min (segment, numSamples (in) - begin);
                    if (mode <= 1)
                        for (int pos = 0, step = mode == 0 ? kMaxBlock : 1; pos < len; pos += step)
                            processAt (lim, out, begin + pos, std::min (step, len - pos));
                    else
                        testutil::forRandomBlocks (len, mode, seed + static_cast<uint32_t> (s),
                                                   [&] (int off, int n) { processAt (lim, out, begin + off, n); });
                }
                return out;
            };

            const Audio whole = run (0, 0);
            CHECK_MSG (sameBits (run (1, 0), whole), "fs %g, %d ch: single samples differ", fs, numCh);
            for (int maxBlock : { 7, kMaxBlock, 3 * kMaxBlock })    // the last one exceeds the prepared size
                CHECK_MSG (sameBits (run (maxBlock, 61), whole), "fs %g, %d ch: random blocks up to %d differ", fs, numCh, maxBlock);
        }

    // Fully linked: two identical channels are the mono result twice.
    const Audio in = hotProgramme (toSamples (0.3, 48000.0), 1, 62);
    CatchLimiter mono = makeLimiter (48000.0, 1, true), dual = makeLimiter (48000.0, 2, true);
    const Audio monoOut = runRandom (mono, in, kMaxBlock, 63);
    const Audio dualOut = runRandom (dual, Audio { in[0], in[0] }, kMaxBlock, 64);
    CHECK (sameBits (Audio { dualOut[0] }, monoOut) && sameBits (Audio { dualOut[1] }, monoOut));
}

void testNoAllocation()
{
    for (double fs : { 44100.0, 96000.0 })
        for (int numCh : { 1, 2 })
        {
            const Audio in = hotProgramme (toSamples (0.3, fs), numCh, 70);
            CatchLimiter lim = makeLimiter (fs, numCh, true);
            long allocs = 0;
            runRandom (lim, in, 3 * kMaxBlock, 71, &allocs);
            {
                AllocGuard guard;
                lim.setTruePeak (false);
                lim.reset();
                const float meter = lim.lastReductionDb() + static_cast<float> (lim.latency());
                (void) meter;
                allocs += guard.count();
            }
            runRandom (lim, in, kMaxBlock, 72, &allocs);
            CHECK_MSG (allocs == 0, "fs %g, %d ch: %ld allocations", fs, numCh, allocs);
        }
}

void testSilenceAndExtremes()
{
    for (double fs : { 44100.0, 96000.0 })
        for (bool tp : { false, true })
        {
            // Silence from the start is exact silence.
            CatchLimiter lim = makeLimiter (fs, 2, tp);
            const Audio silence = zeros (toSamples (0.5, fs), 2);
            CHECK (sameBits (runRandom (lim, silence, kMaxBlock, 80), silence));
            CHECK (lim.lastReductionDb() == 0.0f);

            // After hot material the output and the gain reduction return to exact zero.
            runRandom (lim, hotProgramme (toSamples (0.3, fs), 2, 81), kMaxBlock, 82);
            Audio tail = runRandom (lim, silence, kMaxBlock, 83);
            CHECK_MSG (lim.lastReductionDb() == 0.0f, "fs %g, TP %d: reduction still %g dB after 0.5 s of silence", fs, tp ? 1 : 0,
                       static_cast<double> (lim.lastReductionDb()));
            tail = runRandom (lim, silence, kMaxBlock, 84);
            CHECK (sameBits (tail, silence));

            // Huge, infinite, NaN and zero input: finite and bounded output, then normal service again.
            const float big = std::numeric_limits<float>::max(), inf = std::numeric_limits<float>::infinity();
            const float specials[] = { 1.0e30f, -1.0e30f, big, -big, 0.0f, inf, -inf, std::numeric_limits<float>::quiet_NaN() };
            Audio wild = zeros (toSamples (0.1, fs), 2);
            for (int i = 0; i < numSamples (wild); ++i)
                for (int ch = 0; ch < 2; ++ch)
                    wild[ch][i] = specials[(i / 3 + ch) % 8];
            const Audio wildOut = runRandom (lim, wild, kMaxBlock, 85);
            bool finite = true;
            for (const auto& ch : wildOut)
                for (float v : ch)
                    finite = finite && std::isfinite (v) && std::abs (v) <= 1.0f;
            CHECK_MSG (finite, "fs %g, TP %d: non-finite or unbounded output", fs, tp ? 1 : 0);
            CHECK (std::isfinite (lim.lastReductionDb()));

            runRandom (lim, silence, kMaxBlock, 86);
            const Audio quiet { testutil::noise (toSamples (0.2, fs), 87, 0.25f), testutil::noise (toSamples (0.2, fs), 88, 0.25f) };
            CHECK_MSG (sameBits (runRandom (lim, quiet, kMaxBlock, 89), delayed (quiet, lim.latency())),
                       "fs %g, TP %d: does not recover after extreme input", fs, tp ? 1 : 0);
        }
}

void reportSpeed()
{
    const double fs = 48000.0;
    const int total = toSamples (10.0, fs);
    Audio buffer { testutil::noise (total, 90, 2.0f), testutil::noise (total, 91, 2.0f) };
    CatchLimiter lim = makeLimiter (fs, 2, true);
    const auto start = std::chrono::steady_clock::now();
    for (int pos = 0; pos < total; pos += kMaxBlock)
        processAt (lim, buffer, pos, std::min (kMaxBlock, total - pos));
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
    std::printf ("timing: stereo 48 kHz, True Peak on: %.0f ns per frame, %.0fx real time\n", 1e9 * seconds / total, (total / fs) / seconds);
}

} // namespace

int main()
{
    testDetectorQuarterRate();
    testDetectorFullScaleSine();
    testDetectorNoise();
    testDetectorLatencyAndBound();
    testOutputBound();
    testBelowCeilingIsDelay();
    testTruePeakOutput();
    testBrickWall();
    testLatency();
    testBlockSizeInvariance();
    testNoAllocation();
    testSilenceAndExtremes();
    reportSpeed();
    return testutil::finish ("test_catch");
}
