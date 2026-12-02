// Tests for PsychoModel: the masking threshold after the FFT ear model of ITU-R BS.1387.
//
// Expectations come from closed forms, from numbers worked out by hand, and from a slow reference
// model written in this file straight from the formulas in the task (double precision, every
// masker spread over every band with pow(), no tables, nothing cut off). The implementation's own
// output is only compared with itself where that is the property under test (determinism,
// reset, the build without refinements).
//
// This file is compiled twice (see tests/modules/psycho.cmake). The second time, with
// LUFSMAXX_TEST_PSYCHO_PLAIN_TU defined, it only holds a copy of the model built with
// LUFSMAXX_PSYCHO_NO_REFINEMENTS in namespace lufsmaxx_plain, behind the small interface below.

#include <vector>

namespace plainmodel {

struct Handle;
/** tuningValues: every PsychoTuning field in visit() order. */
Handle* create (double sampleRate, int fftSize, int hopSize, const std::vector<float>& tuningValues);
void destroy (Handle* h) noexcept;
int numBands (const Handle* h) noexcept;
void maskingThreshold (Handle* h, const float* powerSpectrum, float* maskOut) noexcept;

} // namespace plainmodel

#if defined (LUFSMAXX_TEST_PSYCHO_PLAIN_TU)

//==============================================================================================
// Second translation unit: the model without its refinement code.

#define LUFSMAXX_PSYCHO_NO_REFINEMENTS 1
#define lufsmaxx lufsmaxx_plain
#include "../dsp/src/PsychoModel.cpp"
#undef lufsmaxx

namespace plainmodel {

struct Handle { lufsmaxx_plain::PsychoModel model; };

namespace {
struct ApplyValues
{
    const std::vector<float>& values;
    size_t next = 0;
    void operator() (const char*, float& field) { field = values.at (next++); }
};
} // namespace

Handle* create (double sampleRate, int fftSize, int hopSize, const std::vector<float>& tuningValues)
{
    lufsmaxx_plain::PsychoTuning tuning;
    tuning.visit (ApplyValues { tuningValues });
    auto* h = new Handle;
    h->model.prepare (sampleRate, fftSize, hopSize, tuning);
    return h;
}

void destroy (Handle* h) noexcept { delete h; }
int numBands (const Handle* h) noexcept { return h->model.numBands(); }
void maskingThreshold (Handle* h, const float* powerSpectrum, float* maskOut) noexcept { h->model.maskingThreshold (powerSpectrum, maskOut); }

} // namespace plainmodel

#else

//==============================================================================================
// Main translation unit: the tests.

#include "TestUtil.h"
#include "lufsmaxx/PsychoModel.h"

#include <algorithm>
#include <chrono>
#include <complex>
#include <cstring>
#include <limits>

using namespace lufsmaxx;
using testutil::AllocGuard;

namespace {

constexpr double kPiTest = 3.14159265358979323846;
const double kRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };

using Spectrum = std::vector<float>;
using Bands = std::vector<float>;

/** The frame the speed selector analyses: 40 ms rounded up to a power of two, hop a quarter. */
int frameSizeFor (double fs) { return 2048 * rateFactor (fs); }

size_t sz (int n) { return static_cast<size_t> (n); }

//----------------------------------------------------------------------------------------------
// The test's own STFT front end.

void fft (std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();

    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap (a[i], a[j]);
    }

    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double angle = -2.0 * kPiTest / static_cast<double> (len);
        const std::complex<double> step (std::cos (angle), std::sin (angle));

        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0, 0.0);

            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k];
                const auto v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= step;
            }
        }
    }
}

/** |X[k]|^2, k = 0..n/2, of the frame times a periodic Hann window, un-normalised FFT. */
Spectrum hannPowerSpectrum (const float* frame, int n)
{
    std::vector<std::complex<double>> a (sz (n));

    for (int i = 0; i < n; ++i)
        a[sz (i)] = static_cast<double> (frame[i]) * (0.5 - 0.5 * std::cos (2.0 * kPiTest * i / n));

    fft (a);

    Spectrum ps (sz (n / 2 + 1));
    for (int k = 0; k <= n / 2; ++k)
        ps[sz (k)] = static_cast<float> (std::norm (a[sz (k)]));
    return ps;
}

std::vector<Spectrum> framesOf (const std::vector<float>& signal, int n, int hop)
{
    std::vector<Spectrum> frames;
    for (int start = 0; start + n <= static_cast<int> (signal.size()); start += hop)
        frames.push_back (hannPowerSpectrum (signal.data() + start, n));
    return frames;
}

Spectrum silentSpectrum (int n) { return Spectrum (sz (n / 2 + 1), 0.0f); }

/** Every bin as strong as the peak of a full-scale sine. */
Spectrum loudSpectrum (int n)
{
    const float peak = static_cast<float> (0.25 * n * 0.25 * n);
    return Spectrum (sz (n / 2 + 1), peak);
}

/** Random power spectrum with a wide spread of levels, up to about full scale. */
Spectrum randomSpectrum (int n, uint32_t seed, double decades = 8.0)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<double> d (-decades, 0.0);
    Spectrum ps (sz (n / 2 + 1));
    for (auto& v : ps)
        v = static_cast<float> (std::pow (10.0, d (rng)) * 0.25 * n * 0.25 * n);
    return ps;
}

/** A bit of everything: silence, noise, a tone on a noise floor, a click, very quiet noise,
    a bass tone with a high tone. Long enough for `frames` analysis frames. */
std::vector<float> programme (double fs, int n, int hop, int frames, uint32_t seed)
{
    const int total = n + (frames - 1) * hop;
    std::vector<float> x (sz (total), 0.0f);
    const auto loud = testutil::noise (total, seed, 0.5f);
    const auto quiet = testutil::noise (total, seed + 1, 1.0e-4f);
    const auto floorNoise = testutil::noise (total, seed + 2, 1.0e-3f);
    const auto tone = testutil::sine (total, 1000.0, fs, 1.0f);
    const auto bass = testutil::sine (total, 60.0, fs, 0.8f);
    const auto high = testutil::sine (total, 9000.0, fs, 0.3f);

    const auto fill = [&] (int fromHop, int toHop, const std::vector<float>& src)
    {
        for (int i = fromHop * hop; i < std::min (total, toHop * hop); ++i)
            x[sz (i)] += src[sz (i)];
    };

    fill (5, 11, loud);
    fill (16, 22, tone);
    fill (16, 22, floorNoise);
    if (26 * hop < total)
        x[sz (26 * hop)] = 1.0f;
    fill (29, 33, quiet);
    fill (34, 40, bass);
    fill (34, 40, high);
    return x;
}

//----------------------------------------------------------------------------------------------
// Closed forms of the ear model, as published.

double barkOf (double hz) { return 7.0 * std::asinh (hz / 650.0); }
double hzOf (double bark) { return 650.0 * std::sinh (bark / 7.0); }

double earDb (double hz)
{
    const double f = std::max (hz, 20.0) / 1000.0;
    return -0.6 * 3.64 * std::pow (f, -0.8) + 6.5 * std::exp (-0.6 * (f - 3.3) * (f - 3.3)) - 1.0e-3 * std::pow (f, 3.6);
}

double internalNoiseOf (double fc) { return std::pow (10.0, 0.4 * 0.364 * std::pow (fc / 1000.0, -0.8)); }

double toDb10 (double energy) { return 10.0 * std::log10 (energy); }

//----------------------------------------------------------------------------------------------
/** Slow reference model. Follows the task text step by step. */
class Reference
{
public:
    Reference (double sampleRate, int fftSize, int hopSize, const PsychoTuning& tuning)
        : fs (sampleRate), n (fftSize), hop (hopSize), t (tuning), bpb (tuning.bandsPerBark)
    {
        const double top = std::min (static_cast<double> (t.highestHz), 0.5 * fs);
        const double zLow = barkOf (t.lowestHz);
        const double zHigh = barkOf (top);
        nb = static_cast<int> (std::ceil ((zHigh - zLow) * bpb));

        for (int i = 0; i < nb; ++i)
        {
            const double zl = zLow + i / bpb;
            const double zu = std::min (zLow + (i + 1) / bpb, zHigh);
            lowHz.push_back (hzOf (zl));
            highHz.push_back (hzOf (zu));
            centre.push_back (hzOf (0.5 * (zl + zu)));
        }

        const double binHz = fs / n;
        const double scale = std::pow (10.0, t.fullScaleDbSpl / 10.0) / (0.25 * n * 0.25 * n);
        for (int k = 0; k <= n / 2; ++k)
            binWeight.push_back (scale * std::pow (10.0, earDb (k * binHz) / 10.0));

        unitSpread = rawSpread (std::vector<double> (sz (nb), 1.0));
        forward.assign (sz (nb), 0.0);
        tonality.assign (sz (nb), 0.0);
        slow.assign (sz (nb), 1.0e-12);
        onsetLeft.assign (sz (nb), 0.0);
        inDoubt.assign (sz (nb), 0);
    }

    int numBands() const { return nb; }
    double centreHz (int i) const { return centre[sz (i)]; }
    int bandContaining (double hz) const
    {
        for (int i = 0; i < nb; ++i)
            if (hz >= lowHz[sz (i)] && hz < highHz[sz (i)])
                return i;
        return -1;
    }

    /** Share of bin k that lies inside band i. */
    double overlap (int i, int k) const
    {
        const double binHz = fs / n;
        const double width = std::min (highHz[sz (i)], (k + 0.5) * binHz) - std::max (lowHz[sz (i)], (k - 0.5) * binHz);
        return width > 0.0 ? width / binHz : 0.0;
    }

    /** Steps 1 to 3 without the floor. */
    std::vector<double> group (const Spectrum& ps) const
    {
        const double binHz = fs / n;
        std::vector<double> out (sz (nb), 0.0);

        for (int i = 0; i < nb; ++i)
        {
            const int from = std::max (0, static_cast<int> (lowHz[sz (i)] / binHz) - 1);
            const int to = std::min (n / 2, static_cast<int> (highHz[sz (i)] / binHz) + 2);
            for (int k = from; k <= to; ++k)
                out[sz (i)] += overlap (i, k) * static_cast<double> (ps[sz (k)]) * binWeight[sz (k)];
        }
        return out;
    }

    /** Step 5 before the division by the flat-spectrum result. */
    std::vector<double> rawSpread (const std::vector<double>& e) const
    {
        std::vector<double> sum (sz (nb), 0.0);
        std::vector<double> s (sz (nb));

        for (int j = 0; j < nb; ++j)
        {
            const double level = toDb10 (e[sz (j)]);
            const double upper = std::max (4.0, 24.0 + 230.0 / centre[sz (j)] - 0.2 * level);
            double area = 0.0;

            for (int i = 0; i < nb; ++i)
            {
                const double barks = std::abs (i - j) / bpb;
                s[sz (i)] = std::pow (10.0, -(i < j ? 27.0 : upper) * barks / 10.0);
                area += s[sz (i)];
            }

            for (int i = 0; i < nb; ++i)
                sum[sz (i)] += std::pow (e[sz (j)] * s[sz (i)] / area, 0.4);
        }

        for (auto& v : sum)
            v = std::pow (v, 1.0 / 0.4);
        return sum;
    }

    /** Steps 1 to 8 for the next frame. */
    std::vector<double> mask (const Spectrum& ps)
    {
        const double binHz = fs / n;
        auto band = group (ps);
        std::vector<double> e (sz (nb));

        for (int i = 0; i < nb; ++i)
        {
            band[sz (i)] = std::max (band[sz (i)], 1.0e-12);
            e[sz (i)] = band[sz (i)] + internalNoiseOf (centre[sz (i)]);
        }

        const auto raw = rawSpread (e);
        std::vector<double> out (sz (nb));

        for (int i = 0; i < nb; ++i)
        {
            const double es = raw[sz (i)] / unitSpread[sz (i)];
            const double tau = t.forwardMaskMinSec + (100.0 / centre[sz (i)]) * (static_cast<double> (t.forwardMask100HzSec) - t.forwardMaskMinSec);
            const double a = std::exp (-hop / (fs * tau));
            forward[sz (i)] = a * forward[sz (i)] + (1.0 - a) * es;
            const double et = std::max (forward[sz (i)], es);
            const double offsetDb = std::max (static_cast<double> (t.maskOffsetMinDb), t.maskOffsetPerBarkDb * (i / bpb));
            out[sz (i)] = et / std::pow (10.0, offsetDb / 10.0);
        }

        if (t.tonalityDb != 0.0f || t.noiseBonusDb != 0.0f)
        {
            const int half = static_cast<int> (std::lround (t.tonalityWidthBark * bpb));
            const double keep = std::exp (-hop / (fs * t.tonalitySmoothSec));

            for (int i = 0; i < nb; ++i)
            {
                const double from = lowHz[sz (std::max (0, i - half))];
                const double to = highHz[sz (std::min (nb - 1, i + half))];
                double sum = 0.0, logSum = 0.0;
                int count = 0;

                for (int k = 0; k <= n / 2; ++k)
                    if (k * binHz >= from && k * binHz < to)
                    {
                        const double p = std::max (static_cast<double> (ps[sz (k)]) * binWeight[sz (k)], 1.0e-12);
                        sum += p;
                        logSum += std::log (p);
                        ++count;
                    }

                double target = 0.0;
                if (count > 1)
                {
                    const double flatnessDb = toDb10 (std::exp (logSum / count) / (sum / count));
                    target = std::clamp ((t.tonalityNoiseFlatnessDb - flatnessDb) / (static_cast<double> (t.tonalityNoiseFlatnessDb) - t.tonalityToneFlatnessDb), 0.0, 1.0);
                }

                double& ton = tonality[sz (i)];
                ton = target + keep * (ton - target);
                out[sz (i)] *= std::pow (10.0, (t.noiseBonusDb * (1.0 - ton) - t.tonalityDb * ton) / 10.0);
            }
        }

        if (t.onsetBonusDb != 0.0f)
        {
            const double ratio = std::pow (10.0, t.onsetThresholdDb / 10.0);
            const double keep = std::exp (-hop / (fs * t.onsetAverageSec));
            const double step = hop / (fs * t.onsetSec);
            // A bonus that was or was not started shows for this many frames, one to spare.
            const int bonusFrames = static_cast<int> (std::ceil (1.0 / step)) + 1;

            for (int i = 0; i < nb; ++i)
            {
                const double energy = band[sz (i)];
                const bool onset = energy > slow[sz (i)] * ratio;

                if (inDoubt[sz (i)] > 0)
                    --inDoubt[sz (i)];

                if (std::abs (std::log10 (energy / (slow[sz (i)] * ratio))) < kOnsetGuardDecades)
                    inDoubt[sz (i)] = bonusFrames;      // too close to call
                else if (onset)
                    inDoubt[sz (i)] = 0;                // a clear onset starts the bonus afresh either way

                if (onset)
                    onsetLeft[sz (i)] = 1.0;
                out[sz (i)] *= std::pow (10.0, t.onsetBonusDb * onsetLeft[sz (i)] / 10.0);
                onsetLeft[sz (i)] = std::max (0.0, onsetLeft[sz (i)] - step);
                slow[sz (i)] = energy + keep * (slow[sz (i)] - energy);
            }
        }

        return out;
    }

    /** False while the last mask() of this band rests on an onset decision that was too close to
        call. An onset is a yes-or-no decision on a threshold, and the model works in single
        precision: when the band energy comes within kOnsetGuardDecades of the threshold, the model
        may rightly decide the other way, and its mask then differs by the whole bonus until that
        bonus has run out. With thousands of decisions on noise a few such ties are certain to
        happen, so the comparison leaves those bands out instead of calling them errors. */
    bool trusted (int band) const { return inDoubt[sz (band)] == 0; }

    /** A relative difference of 2.3e-4 in energy: some fifty times what single-precision sums of a
        few hundred bins can be off by. */
    static constexpr double kOnsetGuardDecades = 1.0e-4;

private:
    double fs;
    int n, hop;
    PsychoTuning t;
    double bpb;
    int nb = 0;
    std::vector<double> lowHz, highHz, centre, binWeight, unitSpread;
    std::vector<double> forward, tonality, slow, onsetLeft;
    std::vector<int> inDoubt;       // frames for which a band's onset bonus is still in doubt
};

//----------------------------------------------------------------------------------------------

/** Largest difference in dB between a mask and its expectation. Huge when anything is not a
    positive finite number. */
double worstDbError (const Bands& got, const std::vector<double>& want)
{
    if (got.size() != want.size())
        return 1.0e9;

    double worst = 0.0;
    for (size_t i = 0; i < got.size(); ++i)
    {
        if (! (got[i] > 0.0f) || ! std::isfinite (got[i]) || ! (want[i] > 0.0))
            return 1.0e9;
        worst = std::max (worst, std::abs (toDb10 (static_cast<double> (got[i]) / want[i])));
    }
    return worst;
}

bool allFiniteAndPositive (const Bands& b)
{
    for (float v : b)
        if (! std::isfinite (v) || ! (v > 0.0f))
            return false;
    return true;
}

Bands maskOf (PsychoModel& m, const Spectrum& ps)
{
    Bands out (sz (m.numBands()));
    m.maskingThreshold (ps.data(), out.data());
    return out;
}

Bands bandsOf (const PsychoModel& m, const Spectrum& ps)
{
    Bands out (sz (m.numBands()));
    m.groupToBands (ps.data(), out.data());
    return out;
}

std::vector<Bands> masksOf (PsychoModel& m, const std::vector<Spectrum>& frames)
{
    std::vector<Bands> out;
    for (const auto& f : frames)
        out.push_back (maskOf (m, f));
    return out;
}

bool sameMasks (const std::vector<Bands>& a, const std::vector<Bands>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (! testutil::identical (a[i], b[i]))
            return false;
    return true;
}

struct CollectValues
{
    std::vector<float>& values;
    void operator() (const char*, float& field) { values.push_back (field); }
};

std::vector<float> valuesOf (PsychoTuning tuning)
{
    std::vector<float> values;
    tuning.visit (CollectValues { values });
    return values;
}

PsychoTuning refinedTuning()
{
    PsychoTuning t;
    t.tonalityDb = 6.0f;
    t.noiseBonusDb = 4.0f;
    t.onsetBonusDb = 5.0f;
    return t;
}

/** How far the fast model may be from the reference. The only modelled difference is that an
    upper skirt stops once it has fallen to -100 dB, which is far below the internal noise. */
constexpr double kModelToleranceDb = 0.02;

//==============================================================================================

void testBandLayout()
{
    {
        PsychoModel fresh;
        CHECK (fresh.numBands() == 0);
        CHECK (fresh.bandCentreHz (0) == 0.0f);
    }

    struct Layout { float bandsPerBark, lowestHz, highestHz; };
    const Layout layouts[] = { { 4.0f, 20.0f, 20000.0f }, { 2.0f, 50.0f, 16000.0f }, { 3.0f, 30.0f, 30000.0f }, { 1.0f, 100.0f, 8000.0f } };

    for (double fs : kRates)
        for (const auto& layout : layouts)
        {
            PsychoTuning t;
            t.bandsPerBark = layout.bandsPerBark;
            t.lowestHz = layout.lowestHz;
            t.highestHz = layout.highestHz;

            PsychoModel m;
            m.prepare (fs, frameSizeFor (fs), frameSizeFor (fs) / 4, t);

            const double zLow = barkOf (layout.lowestHz);
            const double zHigh = barkOf (std::min (static_cast<double> (layout.highestHz), 0.5 * fs));
            const double span = (zHigh - zLow) * layout.bandsPerBark;
            const int expected = static_cast<int> (std::ceil (span));
            CHECK_MSG (m.numBands() == expected, "%d bands, expected %d at %.0f Hz", m.numBands(), expected, fs);

            if (m.numBands() != expected)
                continue;

            double worst = 0.0;
            for (int i = 0; i < expected; ++i)
            {
                const double zl = zLow + i / static_cast<double> (layout.bandsPerBark);
                const double zu = std::min (zLow + (i + 1) / static_cast<double> (layout.bandsPerBark), zHigh);
                const double fc = hzOf (0.5 * (zl + zu));
                worst = std::max (worst, std::abs (m.bandCentreHz (i) / fc - 1.0));
            }
            CHECK_MSG (worst < 1.0e-6, "band centre off by %.3g (relative) at %.0f Hz", worst, fs);
            CHECK (m.bandCentreHz (-1) == 0.0f);
            CHECK (m.bandCentreHz (expected) == 0.0f);
        }

    // Hand-worked numbers for the default layout: z(20 Hz) = 0.21535, z(20 kHz) = 28.83948,
    // 4 bands per Bark: 114.497 -> 115 bands at every supported rate (20 kHz is below Nyquist).
    // Band 0 is centred on z = 0.34035 (31.61 Hz), band 33 on z = 8.59035 (1013.6 Hz), and the
    // last band, cut short at 20 kHz, on z = 28.77742 (19822.5 Hz).
    for (double fs : kRates)
    {
        PsychoModel m;
        m.prepare (fs, frameSizeFor (fs), frameSizeFor (fs) / 4, PsychoTuning());
        CHECK (m.numBands() == 115);
        CHECK_NEAR (m.bandCentreHz (0), 31.61, 0.01);
        CHECK_NEAR (m.bandCentreHz (33), 1013.6, 0.1);
        CHECK_NEAR (m.bandCentreHz (114), 19822.5, 1.0);
    }

    // The upper edge follows Nyquist when highestHz is above it.
    {
        PsychoTuning t;
        t.highestHz = 30000.0f;
        PsychoModel low, high;
        low.prepare (44100.0, 2048, 512, t);
        high.prepare (96000.0, 4096, 1024, t);
        CHECK (low.numBands() == static_cast<int> (std::ceil ((barkOf (22050.0) - barkOf (20.0)) * 4.0)));
        CHECK (high.numBands() == static_cast<int> (std::ceil ((barkOf (30000.0) - barkOf (20.0)) * 4.0)));
        CHECK (high.numBands() > low.numBands());
    }

    // Nothing to analyse: no bands, and the calls do nothing.
    {
        PsychoModel m;
        m.prepare (0.0, 2048, 512, PsychoTuning());
        CHECK (m.numBands() == 0);
        float untouched = 123.0f;
        const Spectrum ps = silentSpectrum (2048);
        m.maskingThreshold (ps.data(), &untouched);
        m.groupToBands (ps.data(), &untouched);
        CHECK (untouched == 123.0f);
    }
}

//----------------------------------------------------------------------------------------------

/** Ear weighting in dB read back from the model: one bin carries the power of a full-scale sine,
    so the sum over the bands is 10^(fullScaleDbSpl/10) times the weighting of that bin. */
double measuredEarDb (const PsychoModel& m, int fftSize, int bin, float fullScaleDbSpl)
{
    Spectrum ps = silentSpectrum (fftSize);
    ps[sz (bin)] = static_cast<float> (0.25 * fftSize * 0.25 * fftSize);
    double sum = 0.0;
    for (float v : bandsOf (m, ps))
        sum += v;
    return toDb10 (sum) - fullScaleDbSpl;
}

void testEarWeighting()
{
    const PsychoTuning t;

    // 51.2 kHz with 1024 points puts bins exactly on 100 Hz, 1 kHz, 3.3 kHz and 10 kHz.
    // Expected values worked out by hand from
    // W = -0.6 * 3.64 f^-0.8 + 6.5 exp (-0.6 (f - 3.3)^2) - 1e-3 f^3.6, f in kHz.
    {
        PsychoModel m;
        m.prepare (51200.0, 1024, 256, t);
        const struct { double hz, db; } points[] = { { 100.0, -13.76616 }, { 1000.0, -1.91307 }, { 3300.0, 5.58612 }, { 10000.0, -4.32721 } };

        for (const auto& p : points)
        {
            const int bin = static_cast<int> (std::lround (p.hz / 50.0));
            const double got = measuredEarDb (m, 1024, bin, t.fullScaleDbSpl);
            CHECK_NEAR (got, p.db, 2.0e-3);
            CHECK_NEAR (got, earDb (p.hz), 2.0e-3);
        }
    }

    // Supported rates: the bin nearest to each of those frequencies, against the formula at the
    // frequency of that bin.
    for (double fs : kRates)
    {
        const int n = frameSizeFor (fs);
        PsychoModel m;
        m.prepare (fs, n, n / 4, t);

        for (double hz : { 100.0, 1000.0, 3300.0, 10000.0, 15000.0 })
        {
            const int bin = static_cast<int> (std::lround (hz * n / fs));
            CHECK_NEAR (measuredEarDb (m, n, bin, t.fullScaleDbSpl), earDb (bin * fs / n), 2.0e-3);
        }
    }

    // Below 20 Hz the weighting is that of 20 Hz (-49.92749 dB). With 1024 points at 48 kHz
    // bin 0 reaches up to 23.4375 Hz, so 3.4375 Hz of its 46.875 Hz lie in the first band.
    {
        PsychoModel m;
        m.prepare (48000.0, 1024, 256, t);
        CHECK_NEAR (measuredEarDb (m, 1024, 0, t.fullScaleDbSpl), -49.92749 + toDb10 (3.4375 / 46.875), 2.0e-3);
    }

    // The listening level moves everything by the same amount.
    {
        PsychoTuning louder;
        louder.fullScaleDbSpl = 100.0f;
        PsychoModel m;
        m.prepare (48000.0, 2048, 512, louder);
        CHECK_NEAR (measuredEarDb (m, 2048, 43, 100.0f), earDb (43 * 48000.0 / 2048.0), 2.0e-3);
    }
}

//----------------------------------------------------------------------------------------------

void testGrouping()
{
    for (double fs : kRates)
        for (int n : { frameSizeFor (fs) / 2, frameSizeFor (fs) })
        {
            const PsychoTuning t;
            PsychoModel m;
            m.prepare (fs, n, n / 4, t);
            const Reference ref (fs, n, n / 4, t);
            CHECK (m.numBands() == ref.numBands());
            if (m.numBands() != ref.numBands())
                continue;

            const Spectrum ps = randomSpectrum (n, 77);
            const Bands got = bandsOf (m, ps);
            const auto want = ref.group (ps);

            double worst = 0.0;
            double gotSum = 0.0;
            for (size_t i = 0; i < got.size(); ++i)
            {
                worst = std::max (worst, std::abs (got[i] / want[i] - 1.0));
                gotSum += got[i];
            }
            CHECK_MSG (worst < 2.0e-5, "band energy off by %.3g (relative) at %.0f Hz, N %d", worst, fs, n);

            // Energy conservation: every bin, weighted, lands in the bands in proportion to the
            // part of it that lies between lowestHz and highestHz.
            const double binHz = fs / n;
            const double scale = std::pow (10.0, t.fullScaleDbSpl / 10.0) / (0.25 * n * 0.25 * n);
            double wantSum = 0.0;
            for (int k = 0; k <= n / 2; ++k)
            {
                const double inside = std::min (static_cast<double> (t.highestHz), (k + 0.5) * binHz) - std::max (static_cast<double> (t.lowestHz), (k - 0.5) * binHz);
                if (inside > 0.0)
                    wantSum += inside / binHz * static_cast<double> (ps[sz (k)]) * scale * std::pow (10.0, earDb (k * binHz) / 10.0);
            }
            CHECK_MSG (std::abs (gotSum / wantSum - 1.0) < 1.0e-5, "sum over bands %.9g, weighted bins %.9g", gotSum, wantSum);

            // Twice the power is exactly twice the band energy.
            Spectrum doubled = ps;
            for (auto& v : doubled)
                v *= 2.0f;
            Bands twice = got;
            for (auto& v : twice)
                v *= 2.0f;
            CHECK (testutil::identical (bandsOf (m, doubled), twice));

            // Silence in, exact silence out.
            const Bands silent = bandsOf (m, silentSpectrum (n));
            CHECK (std::all_of (silent.begin(), silent.end(), [] (float v) { return v == 0.0f; }));
        }

    // A different layout, including one where bins are much wider than the low bands.
    {
        PsychoTuning t;
        t.bandsPerBark = 3.0f;
        t.lowestHz = 40.0f;
        t.highestHz = 30000.0f;
        for (int n : { 256, 4096 })
        {
            PsychoModel m;
            m.prepare (96000.0, n, n / 4, t);
            const Reference ref (96000.0, n, n / 4, t);
            const Spectrum ps = randomSpectrum (n, 5, 4.0);
            const Bands got = bandsOf (m, ps);
            const auto want = ref.group (ps);
            CHECK (got.size() == want.size());
            double worst = 0.0;
            for (size_t i = 0; i < std::min (got.size(), want.size()); ++i)
                worst = std::max (worst, std::abs (got[i] / want[i] - 1.0));
            CHECK_MSG (worst < 2.0e-5, "band energy off by %.3g (relative), N %d", worst, n);
        }
    }
}

//----------------------------------------------------------------------------------------------

/** Largest difference in dB between the model and the reference over a run of frames. Bands the
    reference cannot vouch for (Reference::trusted) are left out and counted in leftOut. */
double worstErrorOverFrames (PsychoModel& m, Reference& ref, const std::vector<Spectrum>& frames, int* leftOut = nullptr)
{
    double worst = 0.0;

    for (const auto& f : frames)
    {
        const Bands got = maskOf (m, f);
        const auto want = ref.mask (f);
        if (got.size() != want.size())
            return 1.0e9;

        Bands gotKept;
        std::vector<double> wantKept;

        for (size_t i = 0; i < got.size(); ++i)
        {
            if (ref.trusted (static_cast<int> (i)))
            {
                gotKept.push_back (got[i]);
                wantKept.push_back (want[i]);
            }
            else if (leftOut != nullptr)
            {
                ++*leftOut;
            }
        }

        worst = std::max (worst, worstDbError (gotKept, wantKept));
    }

    return worst;
}

void testAgainstReference()
{
    double worstSeen = 0.0;

    // The default model on a mixed programme, at every rate.
    for (double fs : kRates)
    {
        const int n = frameSizeFor (fs);
        const int hop = n / 4;
        const PsychoTuning t;
        PsychoModel m;
        m.prepare (fs, n, hop, t);
        Reference ref (fs, n, hop, t);

        const auto frames = framesOf (programme (fs, n, hop, 42, 100), n, hop);
        CHECK (frames.size() == 42);
        const double worst = worstErrorOverFrames (m, ref, frames);
        worstSeen = std::max (worstSeen, worst);
        CHECK_MSG (worst < kModelToleranceDb, "mask off by %.4f dB at %.0f Hz", worst, fs);
    }

    // Other frame sizes and hops, and levels from far below to far above full scale. The loudest
    // spectra push the upper slope onto its 4 dB per Bark limit.
    for (int n : { 512, 1024, 4096 })
        for (int hop : { n / 8, n / 2 })
        {
            const PsychoTuning t;
            PsychoModel m;
            m.prepare (48000.0, n, hop, t);
            Reference ref (48000.0, n, hop, t);

            std::vector<Spectrum> frames;
            for (uint32_t i = 0; i < 6; ++i)
            {
                Spectrum ps = randomSpectrum (n, 300 + i, 6.0);
                const float gain = std::pow (10.0f, (static_cast<float> (i) - 3.0f) * 2.0f);   // -60 dB .. +40 dB
                for (auto& v : ps)
                    v *= gain;
                frames.push_back (ps);
                frames.push_back (silentSpectrum (n));
            }

            const double worst = worstErrorOverFrames (m, ref, frames);
            worstSeen = std::max (worstSeen, worst);
            CHECK_MSG (worst < kModelToleranceDb, "mask off by %.4f dB, N %d, hop %d", worst, n, hop);
        }

    // Every tuning value of the masker path changed.
    {
        PsychoTuning t;
        t.fullScaleDbSpl = 105.0f;
        t.bandsPerBark = 3.0f;
        t.lowestHz = 40.0f;
        t.highestHz = 16000.0f;
        t.forwardMaskMinSec = 0.004f;
        t.forwardMask100HzSec = 0.05f;
        t.maskOffsetMinDb = 5.0f;
        t.maskOffsetPerBarkDb = 0.5f;

        for (double fs : { 44100.0, 96000.0 })
        {
            const int n = frameSizeFor (fs);
            const int hop = n / 4;
            PsychoModel m;
            m.prepare (fs, n, hop, t);
            Reference ref (fs, n, hop, t);
            const double worst = worstErrorOverFrames (m, ref, framesOf (programme (fs, n, hop, 42, 7), n, hop));
            worstSeen = std::max (worstSeen, worst);
            CHECK_MSG (worst < kModelToleranceDb, "mask off by %.4f dB with changed tuning at %.0f Hz", worst, fs);
        }
    }

    std::printf ("  largest difference to the slow reference: %.5f dB\n", worstSeen);
}

//----------------------------------------------------------------------------------------------

void testSilence()
{
    for (double fs : kRates)
    {
        const int n = frameSizeFor (fs);
        const PsychoTuning t;
        PsychoModel m;
        m.prepare (fs, n, n / 4, t);
        Reference ref (fs, n, n / 4, t);
        const Spectrum silence = silentSpectrum (n);

        const Bands first = maskOf (m, silence);
        CHECK (allFiniteAndPositive (first));
        // Internal noise through spreading and offset.
        CHECK_MSG (worstDbError (first, ref.mask (silence)) < kModelToleranceDb, "silence mask off at %.0f Hz", fs);

        // With no signal the mask is the internal noise, spread and lowered by the offset. The
        // spreading of a smooth spectrum changes little, so the result stays within a few dB of
        // noise minus offset: a coarse but independent check of the absolute level.
        for (int i = 8; i < m.numBands() - 8; i += 8)
        {
            const double offsetDb = std::max (3.0, 0.25 * (i / 4.0));
            const double expectDb = toDb10 (internalNoiseOf (ref.centreHz (i))) - offsetDb;
            CHECK_NEAR (toDb10 (first[sz (i)]), expectDb, 2.5);
        }

        // It does not move while the silence lasts.
        bool steady = true;
        for (int f = 0; f < 50; ++f)
            steady = steady && testutil::identical (maskOf (m, silence), first);
        CHECK (steady);
    }
}

//----------------------------------------------------------------------------------------------

void testSineMask()
{
    const double fs = 48000.0;
    const int n = 2048, hop = 512;
    const PsychoTuning t;
    Reference layout (fs, n, hop, t);
    const int peakBand = layout.bandContaining (1000.0);
    CHECK (peakBand == 33);     // hand-worked: (z(1 kHz) - z(20 Hz)) * 4 = (8.51137 - 0.21535) * 4 = 33.18

    PsychoModel m;
    m.prepare (fs, n, hop, t);
    const Bands silence = maskOf (m, silentSpectrum (n));

    // A full-scale 1 kHz sine: the mask peaks in the band that holds 1 kHz.
    {
        m.reset();
        const auto x = testutil::sine (n, 1000.0, fs, 1.0f);
        const Bands mask = maskOf (m, hannPowerSpectrum (x.data(), n));
        const int top = static_cast<int> (std::max_element (mask.begin(), mask.end()) - mask.begin());
        CHECK_MSG (top == peakBand, "mask peaks in band %d, 1 kHz is in band %d", top, peakBand);

        // The level at the peak, worked out by hand from the formulas.
        //  - A Hann window puts 1.5 times the power of the peak bin into the main lobe, so the
        //    sine's ear-weighted energy is 92 + 1.76 - 1.91 (the weighting at 1 kHz) = 91.85 dB.
        //    It falls into bands 32, 33 and 34: 86.76, 90.13 and 74.01 dB.
        //  - A spreading function sums to 1 over the bands, so a band keeps 1 / area of its own
        //    energy. Band 33: upper slope 24 + 230 / 1013.5 - 0.2 * 90.13 = 6.20 dB per Bark or
        //    1.55 dB per band, area = 0.27 (lower skirt) + 1 / (1 - 10^-0.155) = 3.60 or 5.56 dB,
        //    which leaves 84.56 dB. Band 32 (slope 6.88, area 5.22 dB) sends 86.76 - 5.22 - 1.72
        //    = 79.83 dB one band up; band 34 (area 4.25 dB) sends 74.01 - 4.25 - 6.75 = 63.01 dB
        //    one band down.
        //  - Added with the 0.4 power law: 25 * log10 (10^3.382 + 10^3.193 + 10^2.520) = 90.85 dB.
        //    Under that law weak maskers count for more than their energy: what the window leaks
        //    into the bands further out (band 31 holds 58.8 dB) adds another 0.3 dB, 91.17 dB.
        //  - Divided by the same sum for a flat unit spectrum. With the per-band ratios of the
        //    two skirts at 0 dB, l = 10^-0.675 and u = 10^-0.606, that is
        //    (1 + l^0.4 / (1 - l^0.4) + u^0.4 / (1 - u^0.4))^2.5 / (1 + l / (1 - l) + u / (1 - u))
        //    = 3.498^2.5 / 1.597 = 14.3 or 11.55 dB.
        //  - Lowered by the 3 dB masking offset: 91.17 - 11.55 - 3 = 76.6 dB.
        // The peak of the mask therefore lies some 15 dB under the level of the sine: the two
        // normalisations of the published model take 12 dB of that, the offset only 3 dB.
        CHECK_NEAR (toDb10 (mask[sz (peakBand)]), 76.6, 0.3);
    }

    // The slopes are read from a sine that sits exactly on bin 43 (1007.8 Hz, same band), so that
    // no window leakage reaches the bands the slopes are measured on.
    //
    // Maskers add as energy^0.4, so mask^0.4 minus the same for silence is the contribution of
    // the sine alone. Its fall per Bark is the slope of the spreading function.
    const double binHz = fs / n;
    CHECK (layout.bandContaining (43 * binHz) == peakBand);

    const auto contributionDb = [&] (const Bands& mask, int band)
    {
        const double c = std::pow (static_cast<double> (mask[sz (band)]), 0.4) - std::pow (static_cast<double> (silence[sz (band)]), 0.4);
        return toDb10 (std::pow (std::max (c, 1.0e-300), 2.5));
    };

    double upperSlope[2] = { 0.0, 0.0 };
    const float amplitudes[2] = { 1.0f, 0.01f };    // 40 dB apart

    for (int level = 0; level < 2; ++level)
    {
        m.reset();
        const auto x = testutil::sine (n, 43 * binHz, fs, amplitudes[level]);
        const Spectrum ps = hannPowerSpectrum (x.data(), n);
        const Bands mask = maskOf (m, ps);

        // 4 bands per Bark: 4 and 8 bands down are 1 and 2 Bark below, 4 and 12 bands up are
        // 1 and 3 Bark above.
        const double lower = contributionDb (mask, peakBand - 4) - contributionDb (mask, peakBand - 8);
        CHECK_NEAR (lower, 27.0, 0.3);

        upperSlope[level] = (contributionDb (mask, peakBand + 4) - contributionDb (mask, peakBand + 12)) / 2.0;

        // The strongest masker band sets the upper slope: 24 + 230 / fc - 0.2 L. The two weaker
        // bands next to it have steeper skirts and make the sum fall a little faster.
        const double energy = layout.group (ps)[sz (peakBand)] + internalNoiseOf (layout.centreHz (peakBand));
        const double expected = 24.0 + 230.0 / layout.centreHz (peakBand) - 0.2 * toDb10 (energy);
        CHECK_MSG (upperSlope[level] > expected - 0.1 && upperSlope[level] < expected + 1.0,
                   "upper slope %.2f dB/Bark, strongest masker alone %.2f", upperSlope[level], expected);
        CHECK (upperSlope[level] < 27.0);   // shallower than the lower slope
    }

    // 0.2 dB per Bark flatter for every dB of level.
    CHECK_NEAR ((upperSlope[1] - upperSlope[0]) / 40.0, 0.2, 0.01);
}

//----------------------------------------------------------------------------------------------

void testForwardMasking()
{
    const double fs = 48000.0;
    const int n = 2048;
    const PsychoTuning t;
    const Spectrum loud = loudSpectrum (n);
    const Spectrum silence = silentSpectrum (n);

    for (int hop : { 256, 512, 1024 })
    {
        Reference layout (fs, n, hop, t);

        for (double hz : { 100.0, 4000.0 })
        {
            const int band = layout.bandContaining (hz);
            const double tau = 0.008 + (100.0 / layout.centreHz (band)) * (0.030 - 0.008);
            const double a = std::exp (-hop / (fs * tau));

            // Hand check of the time constants. 100 Hz is z = 1.0727, band (1.0727 - 0.2154) * 4
            // = 3.4 -> 3, centred on z = 1.0904 or 101.66 Hz: 8 + 22 * 100 / 101.66 = 29.64 ms.
            // 4 kHz is z = 17.617, band 69, centred on z = 17.590 or 3984.4 Hz: 8.552 ms.
            if (hz == 100.0)
            {
                CHECK (band == 3);
                CHECK_NEAR (tau, 0.02964, 0.00002);
            }
            else
            {
                CHECK (band == 69);
                CHECK_NEAR (tau, 0.008552, 0.000005);
            }

            // One loud frame after reset, then silence. The state starts at 0, so after the loud
            // frame it holds (1 - a) of the loud energy and the first silent frame shows a (1 - a).
            PsychoModel m;
            m.prepare (fs, n, hop, t);
            std::vector<double> v;
            v.push_back (maskOf (m, loud)[sz (band)]);
            for (int f = 0; f < 4; ++f)
                v.push_back (maskOf (m, silence)[sz (band)]);

            CHECK_NEAR (v[1] / v[0], a * (1.0 - a), 2.0e-5);

            // From then on what is left above the silence mask shrinks by a per frame, so
            // successive differences have the ratio a.
            const double ratio = (v[2] - v[3]) / (v[1] - v[2]);
            const double measuredTau = -hop / (fs * std::log (ratio));
            CHECK_MSG (std::abs (measuredTau / tau - 1.0) < 2.0e-3, "tau %.5f s, expected %.5f s (%.0f Hz, hop %d)", measuredTau, tau, hz, hop);

            // After a long loud passage the state holds all of the loud energy: the first silent
            // frame is a times the loud mask.
            m.reset();
            double held = 0.0;
            for (int f = 0; f < 400; ++f)
                held = maskOf (m, loud)[sz (band)];
            CHECK_NEAR (maskOf (m, silence)[sz (band)] / held, a, 2.0e-5);
        }
    }

    // A rising level is followed at once: the mask of a loud frame does not depend on what was
    // quieter before it.
    {
        PsychoModel a, b;
        a.prepare (fs, n, 512, t);
        b.prepare (fs, n, 512, t);
        for (int f = 0; f < 5; ++f)
            maskOf (a, silence);
        CHECK (testutil::identical (maskOf (a, loud), maskOf (b, loud)));
    }
}

//----------------------------------------------------------------------------------------------

void testLevelScaling()
{
    // What "20 dB more in, 20 dB more mask" can mean in this model. The spreading depends on the
    // level by design: for every dB of masker level the upper skirt gets 0.2 dB per Bark flatter.
    // A louder masker keeps a smaller share of its energy in its own band and reaches further up.
    // So the mask follows the level dB for dB only in bands whose own energy sets their mask, and
    // there to within a dB or so. A band in the upper skirt of a louder neighbour gains more than
    // 20 dB, and the more the further up it lies. Both are checked here.
    const double fs = 48000.0;
    const int n = 2048, hop = 512;
    const PsychoTuning t;
    Reference layout (fs, n, hop, t);
    const int nb = layout.numBands();

    PsychoModel m;
    m.prepare (fs, n, hop, t);
    CHECK (m.numBands() == nb);
    if (m.numBands() != nb)
        return;

    // Rise of the mask per band, in dB, when the spectrum gets 20 dB louder.
    const auto riseOf = [&] (const Spectrum& low)
    {
        Spectrum high = low;
        for (auto& v : high)
            v *= 100.0f;

        m.reset();
        const Bands lowMask = maskOf (m, low);
        m.reset();
        const Bands highMask = maskOf (m, high);

        std::vector<double> rise (sz (nb));
        for (int i = 0; i < nb; ++i)
            rise[sz (i)] = toDb10 (static_cast<double> (highMask[sz (i)]) / lowMask[sz (i)]);
        return rise;
    };

    // ---- A tone: the signal dominates in the band that holds it ---------------------------------
    // 1 kHz at -60, -40 and -20 dBFS, each against the same sine 20 dB louder. The band's mask
    // rises by 20 dB less what the wider spreading function of the louder sine takes out of it.
    const int toneBand = layout.bandContaining (1000.0);
    const double fc = layout.centreHz (toneBand);
    const double lowerRatio = std::pow (10.0, -27.0 / (10.0 * t.bandsPerBark));

    // Sum of one masker's spreading function over the bands, in dB (the sums run out long before
    // the band range ends, so they are taken as infinite).
    const auto areaDb = [&] (double levelDb)
    {
        const double upperRatio = std::pow (10.0, -(24.0 + 230.0 / fc - 0.2 * levelDb) / (10.0 * t.bandsPerBark));
        return toDb10 (lowerRatio / (1.0 - lowerRatio) + 1.0 / (1.0 - upperRatio));
    };

    for (float amplitude : { 0.001f, 0.01f, 0.1f })
    {
        const auto x = testutil::sine (n, 1000.0, fs, amplitude);
        const Spectrum ps = hannPowerSpectrum (x.data(), n);
        const auto rise = riseOf (ps);
        const double level = toDb10 (layout.group (ps)[sz (toneBand)]);
        CHECK (level > 20.0 + toDb10 (internalNoiseOf (fc)));     // the sine dominates its band

        CHECK_MSG (std::abs (rise[sz (toneBand)] - 20.0) < 1.5, "tone at %.0f dB: its band rose by %.2f dB", level, rise[sz (toneBand)]);
        CHECK_MSG (rise[sz (toneBand)] < 20.0, "tone at %.0f dB: its band rose by %.2f dB", level, rise[sz (toneBand)]);

        // Three Bark above the loudest pair nothing but the sine's upper skirt is left at both
        // levels. A skirt that is 0.2 * 20 dB per Bark flatter rises by 20 + 12 dB there, less what
        // the sine loses in its own band: the growth of the spreading function's sum.
        if (amplitude == 0.1f)
        {
            const int above = toneBand + 3 * static_cast<int> (t.bandsPerBark);
            const double expected = 20.0 + 0.2 * 20.0 * 3.0 - (areaDb (level + 20.0) - areaDb (level));
            CHECK_NEAR (rise[sz (above)], expected, 1.0);
            CHECK (rise[sz (above)] > 28.0);
        }
    }

    // ---- Broadband: white noise at moderate level ----------------------------------------------
    // The flat power spectrum of white noise, every bin 70 dB under the peak of a full-scale sine
    // (-45 dBFS RMS), against the same 20 dB louder. A band carries the signal when its own energy
    // is 20 dB above its internal noise and no band within one Bark below it is louder (it would
    // sit in that band's skirt). There the mask rises by 20 dB and a little more: the flatter
    // skirts of all the maskers below add up to more under the 0.4 power law.
    //
    // The excess grows with the level (it passes 1.5 dB when this noise is another 10 dB louder)
    // and on the steep fall of the ear weighting above 13 kHz. That is the level-dependent
    // spreading at work, so the check stays at a moderate level and with the bands defined above.
    {
        const float binPower = static_cast<float> (0.25 * n * 0.25 * n * 1.0e-7);
        const Spectrum low (sz (n / 2 + 1), binPower);
        const auto rise = riseOf (low);
        const auto energy = layout.group (low);
        const int oneBark = static_cast<int> (t.bandsPerBark);

        int counted = 0;
        double smallest = 1.0e9, largest = -1.0e9;

        for (int i = 0; i < nb; ++i)
        {
            bool carries = energy[sz (i)] >= 100.0 * internalNoiseOf (layout.centreHz (i));
            for (int j = std::max (0, i - oneBark); j < i; ++j)
                carries = carries && energy[sz (i)] >= energy[sz (j)];

            if (! carries)
                continue;

            ++counted;
            smallest = std::min (smallest, rise[sz (i)]);
            largest = std::max (largest, rise[sz (i)]);
        }

        std::printf ("  +20 dB on white noise: %d bands counted, mask rose by %.2f .. %.2f dB\n", counted, smallest, largest);
        CHECK (counted > 30);
        CHECK_MSG (largest < 21.5, "mask rose by up to %.2f dB", largest);
        CHECK_MSG (smallest > 20.0, "mask rose by as little as %.2f dB", smallest);
    }
}

//----------------------------------------------------------------------------------------------

void testRefinementsOffIsPlain()
{
    for (double fs : kRates)
    {
        const int n = frameSizeFor (fs);
        const int hop = n / 4;
        const auto frames = framesOf (programme (fs, n, hop, 42, 31), n, hop);

        // Refinement amounts at 0, their other settings anything.
        PsychoTuning off;
        off.onsetSec = 0.2f;
        off.tonalityWidthBark = 2.0f;
        off.tonalitySmoothSec = 0.01f;
        off.onsetThresholdDb = 1.0f;
        off.onsetAverageSec = 0.02f;

        PsychoModel m;
        m.prepare (fs, n, hop, off);
        const auto got = masksOf (m, frames);

        plainmodel::Handle* plain = plainmodel::create (fs, n, hop, valuesOf (off));
        CHECK (plainmodel::numBands (plain) == m.numBands());

        std::vector<Bands> want;
        for (const auto& f : frames)
        {
            Bands out (sz (plainmodel::numBands (plain)));
            plainmodel::maskingThreshold (plain, f.data(), out.data());
            want.push_back (out);
        }
        plainmodel::destroy (plain);

        CHECK_MSG (sameMasks (got, want), "refinements at 0 differ from the build without them at %.0f Hz", fs);

        // The comparison can fail: with the refinements on, the masks differ.
        PsychoModel refined;
        refined.prepare (fs, n, hop, refinedTuning());
        CHECK (! sameMasks (masksOf (refined, frames), want));

        // And the build without refinements ignores their tuning values.
        plain = plainmodel::create (fs, n, hop, valuesOf (refinedTuning()));
        std::vector<Bands> ignored;
        for (const auto& f : frames)
        {
            Bands out (sz (plainmodel::numBands (plain)));
            plainmodel::maskingThreshold (plain, f.data(), out.data());
            ignored.push_back (out);
        }
        plainmodel::destroy (plain);
        CHECK (sameMasks (ignored, want));
    }
}

//----------------------------------------------------------------------------------------------

void testTonality()
{
    const double fs = 48000.0;
    const int n = 2048, hop = 512, frames = 40;

    PsychoTuning on;
    on.tonalityDb = 6.0f;
    on.noiseBonusDb = 4.0f;
    const PsychoTuning off;

    Reference layout (fs, n, hop, off);
    const int toneBand = layout.bandContaining (1000.0);
    const int from = layout.bandContaining (500.0);
    const int to = layout.bandContaining (8000.0);

    const auto noiseFrames = framesOf (testutil::noise (n + (frames - 1) * hop, 3, 0.25f), n, hop);
    const auto toneFrames = framesOf (testutil::sine (n + (frames - 1) * hop, 1000.0, fs, 0.5f), n, hop);

    PsychoModel refined, plain;
    refined.prepare (fs, n, hop, on);
    plain.prepare (fs, n, hop, off);

    // White noise: flatness near 0 dB, the mask gets (nearly) the whole noise bonus.
    const auto noiseOn = masksOf (refined, noiseFrames);
    const auto noiseOff = masksOf (plain, noiseFrames);
    double noiseGainDb = 0.0;
    for (int i = from; i <= to; ++i)
    {
        const double gain = toDb10 (static_cast<double> (noiseOn.back()[sz (i)]) / noiseOff.back()[sz (i)]);
        CHECK (gain <= 4.0 + 1.0e-3);
        noiseGainDb += gain / (to - from + 1);
    }
    CHECK_MSG (noiseGainDb > 3.0, "noise: mask raised by %.2f dB on average, bonus is 4 dB", noiseGainDb);

    // A steady sine: flatness far below -30 dB around it, the mask loses the whole tonality amount
    // once the 50 ms smoothing has settled (40 frames are 8 time constants).
    refined.reset();
    plain.reset();
    const auto toneOn = masksOf (refined, toneFrames);
    const auto toneOff = masksOf (plain, toneFrames);
    const double toneGainDb = toDb10 (static_cast<double> (toneOn.back()[sz (toneBand)]) / toneOff.back()[sz (toneBand)]);
    CHECK_NEAR (toneGainDb, -6.0, 0.05);

    // The point of the refinement: noise masks more than a tone of the same level.
    CHECK (noiseGainDb - toneGainDb > 9.0);

    // The smoothing: the first frame after reset starts from "noise-like" and moves 1 - exp (-hop / (fs * 50 ms))
    // of the way to "tonal".
    {
        const double keep = std::exp (-hop / (fs * 0.05));
        const double tonality = 1.0 - keep;
        const double firstGainDb = toDb10 (static_cast<double> (toneOn.front()[sz (toneBand)]) / toneOff.front()[sz (toneBand)]);
        CHECK_NEAR (firstGainDb, 4.0 * (1.0 - tonality) - 6.0 * tonality, 0.01);
    }

    // Frame by frame against the reference, on the mixed programme, at every rate.
    for (double rate : kRates)
    {
        const int size = frameSizeFor (rate);
        PsychoModel m;
        m.prepare (rate, size, size / 4, on);
        Reference ref (rate, size, size / 4, on);
        const double worst = worstErrorOverFrames (m, ref, framesOf (programme (rate, size, size / 4, 42, 55), size, size / 4));
        CHECK_MSG (worst < kModelToleranceDb, "mask with tonality off by %.4f dB at %.0f Hz", worst, rate);
    }

    // Changed tonality settings.
    {
        PsychoTuning t = on;
        t.tonalityWidthBark = 0.5f;
        t.tonalityNoiseFlatnessDb = -1.0f;
        t.tonalityToneFlatnessDb = -20.0f;
        t.tonalitySmoothSec = 0.02f;
        PsychoModel m;
        m.prepare (fs, n, hop, t);
        Reference ref (fs, n, hop, t);
        const double worst = worstErrorOverFrames (m, ref, framesOf (programme (fs, n, hop, 42, 56), n, hop));
        CHECK_MSG (worst < kModelToleranceDb, "mask with changed tonality settings off by %.4f dB", worst);
    }
}

//----------------------------------------------------------------------------------------------

void testOnsets()
{
    const double fs = 48000.0;
    const int n = 2048, hop = 512;

    PsychoTuning on;
    on.onsetBonusDb = 5.0f;
    const PsychoTuning off;

    PsychoModel refined, plain;
    refined.prepare (fs, n, hop, on);
    plain.prepare (fs, n, hop, off);

    const Spectrum silence = silentSpectrum (n);
    const Spectrum steady = randomSpectrum (n, 21, 3.0);
    Spectrum plus3 = steady, plus13 = steady;
    for (auto& v : plus3)
        v *= 2.0f;
    for (auto& v : plus13)
        v *= 20.0f;

    // Bonus in dB that a band received in this frame.
    const auto bonusOf = [&] (const Spectrum& ps, double& lowest, double& highest)
    {
        const Bands a = maskOf (refined, ps);
        const Bands b = maskOf (plain, ps);
        lowest = 1.0e9;
        highest = -1.0e9;
        for (size_t i = 0; i < a.size(); ++i)
        {
            const double db = toDb10 (static_cast<double> (a[i]) / b[i]);
            lowest = std::min (lowest, db);
            highest = std::max (highest, db);
        }
    };

    double lo = 0.0, hi = 0.0;

    // Silence after reset is no onset.
    for (int f = 0; f < 10; ++f)
    {
        bonusOf (silence, lo, hi);
        CHECK (lo == 0.0 && hi == 0.0);
    }

    // A steady sound starts. The slow average (100 ms) of the frames before frame m of the sound
    // is E (1 - k^m) with k = exp (-hop / (fs * 100 ms)) = 0.8988, and the band is at an onset
    // while it is more than 6 dB (a factor of 3.981) above that: k^m > 0.7488, so in frames
    // 0, 1 and 2. From frame 2 the bonus runs down linearly over 50 ms: one frame is 0.2133 of it.
    const double stepPerFrame = hop / (fs * 0.05);
    for (int f = 0; f < 20; ++f)
    {
        bonusOf (steady, lo, hi);
        const double expected = 5.0 * std::max (0.0, 1.0 - std::max (0, f - 2) * stepPerFrame);
        CHECK_MSG (std::abs (lo - expected) < 2.0e-3 && std::abs (hi - expected) < 2.0e-3,
                   "frame %d: onset bonus %.3f .. %.3f dB, expected %.3f", f, lo, hi, expected);
    }

    // 3 dB up is under the threshold; a long time later the average has caught up.
    for (int f = 0; f < 200; ++f)
    {
        bonusOf (plus3, lo, hi);
        CHECK (lo == 0.0 && hi == 0.0);
    }

    // 10 dB up is an onset, in every band at once.
    bonusOf (plus13, lo, hi);
    CHECK_NEAR (lo, 5.0, 2.0e-3);
    CHECK_NEAR (hi, 5.0, 2.0e-3);

    // Falling back is not.
    for (int f = 0; f < 8; ++f)
        bonusOf (plus13, lo, hi);
    bonusOf (steady, lo, hi);
    CHECK (lo == 0.0 && hi == 0.0);

    // Frame by frame against the reference with every refinement on, at every rate. Bands whose
    // onset decision was too close to call are left out (see Reference::trusted); that may only
    // ever be a handful, or the comparison would mean nothing.
    for (double rate : kRates)
    {
        const int size = frameSizeFor (rate);
        const PsychoTuning t = refinedTuning();
        PsychoModel m;
        m.prepare (rate, size, size / 4, t);
        Reference ref (rate, size, size / 4, t);
        const auto frames = framesOf (programme (rate, size, size / 4, 42, 60), size, size / 4);
        int leftOut = 0;
        const double worst = worstErrorOverFrames (m, ref, frames, &leftOut);
        const int compared = static_cast<int> (frames.size()) * m.numBands();
        CHECK_MSG (leftOut * 100 < compared, "%d of %d comparisons left out at %.0f Hz", leftOut, compared, rate);
        CHECK_MSG (worst < kModelToleranceDb, "mask with all refinements off by %.4f dB at %.0f Hz", worst, rate);
    }

    // Changed onset settings.
    {
        PsychoTuning t = refinedTuning();
        t.onsetSec = 0.12f;
        t.onsetThresholdDb = 10.0f;
        t.onsetAverageSec = 0.03f;
        PsychoModel m;
        m.prepare (fs, n, hop, t);
        Reference ref (fs, n, hop, t);
        const auto frames = framesOf (programme (fs, n, hop, 42, 61), n, hop);
        int leftOut = 0;
        const double worst = worstErrorOverFrames (m, ref, frames, &leftOut);
        CHECK (leftOut * 100 < static_cast<int> (frames.size()) * m.numBands());
        CHECK_MSG (worst < kModelToleranceDb, "mask with changed onset settings off by %.4f dB", worst);
    }
}

//----------------------------------------------------------------------------------------------

/** A streaming front end as the plug-in has it: samples arrive in blocks of any size, and
    every `hop` samples the last `n` samples make a frame. Calls onFrame (spectrum). */
class StreamingFrames
{
public:
    StreamingFrames (int fftSize, int hopSize) : n (fftSize), hop (hopSize), history (sz (fftSize), 0.0f) {}

    template <class Fn> void push (const float* x, int count, Fn&& onFrame)
    {
        for (int i = 0; i < count; ++i)
        {
            std::memmove (history.data(), history.data() + 1, sizeof (float) * sz (n - 1));
            history[sz (n - 1)] = x[i];
            if (++sinceFrame == hop)
            {
                sinceFrame = 0;
                onFrame (hannPowerSpectrum (history.data(), n));
            }
        }
    }

private:
    int n, hop, sinceFrame = 0;
    std::vector<float> history;
};

void testStreamingAndDeterminism()
{
    for (double fs : kRates)
        for (bool refinements : { false, true })
        {
            const int n = frameSizeFor (fs);
            const int hop = n / 4;
            const PsychoTuning t = refinements ? refinedTuning() : PsychoTuning();
            const auto signal = programme (fs, n, hop, 24, 900);
            const int total = static_cast<int> (signal.size());

            // The whole signal in one block.
            PsychoModel whole;
            whole.prepare (fs, n, hop, t);
            std::vector<Bands> expected;
            {
                StreamingFrames stream (n, hop);
                stream.push (signal.data(), total, [&] (const Spectrum& ps) { expected.push_back (maskOf (whole, ps)); });
            }
            CHECK (static_cast<int> (expected.size()) == total / hop);

            // Any split into blocks: bit-identical masks, and no allocation inside the model.
            // groupToBands is called in between: it must not disturb the state.
            for (uint32_t seed : { 1u, 2u })
            {
                PsychoModel m;
                m.prepare (fs, n, hop, t);
                Bands mask (sz (m.numBands())), bands (sz (m.numBands()));
                std::vector<Bands> got;
                long allocations = 0;
                StreamingFrames stream (n, hop);

                testutil::forRandomBlocks (total, 3 * hop, seed, [&] (int pos, int count)
                {
                    stream.push (signal.data() + pos, count, [&] (const Spectrum& ps)
                    {
                        {
                            AllocGuard guard;
                            m.groupToBands (ps.data(), bands.data());
                            m.maskingThreshold (ps.data(), mask.data());
                            m.groupToBands (ps.data(), bands.data());
                            allocations += guard.count();
                        }
                        got.push_back (mask);
                    });
                });

                CHECK_MSG (sameMasks (got, expected), "masks depend on the block split at %.0f Hz", fs);
                CHECK_MSG (allocations == 0, "%ld allocations in the model", allocations);

                // reset() gives the state of a freshly prepared model.
                m.reset();
                std::vector<Bands> again;
                StreamingFrames second (n, hop);
                second.push (signal.data(), total, [&] (const Spectrum& ps) { again.push_back (maskOf (m, ps)); });
                CHECK (sameMasks (again, expected));
            }

            // prepare() again gives the same model.
            whole.prepare (fs, n, hop, t);
            std::vector<Bands> again;
            StreamingFrames stream (n, hop);
            stream.push (signal.data(), total, [&] (const Spectrum& ps) { again.push_back (maskOf (whole, ps)); });
            CHECK (sameMasks (again, expected));
        }
}

//----------------------------------------------------------------------------------------------

/** One instance per channel. Two models that take turns on different signals must each give what
    a model on its own gives: nothing is shared between instances. */
void testIndependentInstances()
{
    const double fs = 48000.0;
    const int n = 2048, hop = 512;

    for (bool refinements : { false, true })
    {
        const PsychoTuning t = refinements ? refinedTuning() : PsychoTuning();
        const auto left = framesOf (programme (fs, n, hop, 30, 11), n, hop);
        const std::vector<Spectrum> right (left.rbegin(), left.rend());    // the same frames, back to front

        PsychoModel aloneLeft, aloneRight, l, r;
        for (PsychoModel* m : { &aloneLeft, &aloneRight, &l, &r })
            m->prepare (fs, n, hop, t);

        const auto wantLeft = masksOf (aloneLeft, left);
        const auto wantRight = masksOf (aloneRight, right);

        std::vector<Bands> gotLeft, gotRight;
        for (size_t f = 0; f < left.size(); ++f)
        {
            gotLeft.push_back (maskOf (l, left[f]));
            gotRight.push_back (maskOf (r, right[f]));
        }

        CHECK (sameMasks (gotLeft, wantLeft));
        CHECK (sameMasks (gotRight, wantRight));
        CHECK (! sameMasks (gotLeft, gotRight));

        // A copy carries the state with it and goes on exactly like the original.
        PsychoModel original;
        original.prepare (fs, n, hop, t);
        for (size_t f = 0; f < left.size() / 2; ++f)
            maskOf (original, left[f]);
        PsychoModel copy = original;
        bool same = true;
        for (size_t f = left.size() / 2; f < left.size(); ++f)
            same = same && testutil::identical (maskOf (original, left[f]), maskOf (copy, left[f]));
        CHECK (same);
    }
}

//----------------------------------------------------------------------------------------------

/** The model works frame by frame and adds no delay of its own: the mask of frame f answers to
    frame f. A step in the frame sequence shows where it happens, not before and not after. */
void testNoDelay()
{
    for (double fs : kRates)
    {
        const int n = frameSizeFor (fs);
        const PsychoTuning t;
        PsychoModel m;
        m.prepare (fs, n, n / 4, t);
        Reference ref (fs, n, n / 4, t);
        const Spectrum silence = silentSpectrum (n);
        const Spectrum loud = loudSpectrum (n);

        const Bands rest = maskOf (m, silence);
        ref.mask (silence);
        for (int f = 1; f < 6; ++f)
        {
            CHECK (testutil::identical (maskOf (m, silence), rest));    // nothing ahead of the step
            ref.mask (silence);
        }

        const Bands step = maskOf (m, loud);
        CHECK_MSG (worstDbError (step, ref.mask (loud)) < kModelToleranceDb, "the loud frame is not answered in full at once (%.0f Hz)", fs);

        double smallestRise = 1.0e9;
        for (size_t i = 0; i < step.size(); ++i)
            smallestRise = std::min (smallestRise, toDb10 (static_cast<double> (step[i]) / rest[i]));
        CHECK_MSG (smallestRise > 40.0, "a band rose by only %.1f dB in the loud frame", smallestRise);
    }
}

//----------------------------------------------------------------------------------------------

void testRobustness()
{
    for (double fs : kRates)
        for (bool refinements : { false, true })
        {
            const int n = frameSizeFor (fs);
            const int hop = n / 4;
            const PsychoTuning t = refinements ? refinedTuning() : PsychoTuning();
            PsychoModel m;
            m.prepare (fs, n, hop, t);
            const Spectrum silence = silentSpectrum (n);
            const Bands rest = maskOf (m, silence);
            CHECK (allFiniteAndPositive (rest));

            // Signals at +-1e6: noise, a tone, DC, the Nyquist alternation, a single huge sample.
            std::vector<std::vector<float>> signals;
            signals.push_back (testutil::noise (n, 4, 1.0e6f));
            signals.push_back (testutil::sine (n, 997.0, fs, 1.0e6f));
            signals.push_back (std::vector<float> (sz (n), 1.0e6f));
            signals.push_back (std::vector<float> (sz (n), 1.0e6f));
            for (int i = 1; i < n; i += 2)
                signals.back()[sz (i)] = -1.0e6f;
            signals.push_back (std::vector<float> (sz (n), 0.0f));
            signals.back()[sz (n / 2)] = -1.0e6f;

            bool finite = true;
            for (const auto& x : signals)
            {
                const Spectrum ps = hannPowerSpectrum (x.data(), n);
                for (int f = 0; f < 3; ++f)
                    finite = finite && allFiniteAndPositive (maskOf (m, ps));
                const Bands bands = bandsOf (m, ps);
                for (float v : bands)
                    finite = finite && std::isfinite (v) && v >= 0.0f;
                finite = finite && allFiniteAndPositive (maskOf (m, silence));
            }
            CHECK_MSG (finite, "NaN, Inf or a non-positive mask for +-1e6 input at %.0f Hz", fs);

            // Spectra that should never arrive (NaN, Inf, negative power) must not stick in the state.
            Spectrum broken = randomSpectrum (n, 8);
            broken[3] = std::numeric_limits<float>::quiet_NaN();
            broken[40] = std::numeric_limits<float>::infinity();
            broken[41] = -std::numeric_limits<float>::infinity();
            broken[100] = -1.0e20f;
            broken[sz (n / 4)] = std::numeric_limits<float>::max();
            CHECK (allFiniteAndPositive (maskOf (m, broken)));
            const Bands brokenBands = bandsOf (m, broken);
            CHECK (std::all_of (brokenBands.begin(), brokenBands.end(), [] (float v) { return std::isfinite (v) && v >= 0.0f; }));
            CHECK (allFiniteAndPositive (maskOf (m, silence)));

            // The same in every bin at once, so that every band is at its limit and all the
            // skirts add up: the largest float, infinity, NaN.
            for (float bad : { std::numeric_limits<float>::max(), std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN() })
            {
                const Spectrum allBad (sz (n / 2 + 1), bad);
                bool usable = true;
                for (int f = 0; f < 3; ++f)
                    usable = usable && allFiniteAndPositive (maskOf (m, allBad));
                const Bands badBands = bandsOf (m, allBad);
                usable = usable && std::all_of (badBands.begin(), badBands.end(), [] (float v) { return std::isfinite (v) && v >= 0.0f; });
                usable = usable && allFiniteAndPositive (maskOf (m, silence));
                CHECK_MSG (usable, "NaN, Inf or a non-positive mask when every bin is %g (%.0f Hz)", static_cast<double> (bad), fs);
            }

            // Coming to rest: after all of that, silence brings the mask back to exactly the mask a
            // fresh model gives for silence, and the model then answers a new signal exactly as a
            // fresh model that has only heard silence. Nothing lingers, nothing drifts.
            int framesToRest = -1;
            for (int f = 0; f < 1500; ++f)
            {
                const bool atRest = testutil::identical (maskOf (m, silence), rest);
                if (atRest && framesToRest < 0)
                    framesToRest = f;
                if (! atRest)
                    framesToRest = -1;
            }
            CHECK_MSG (framesToRest >= 0 && framesToRest < 1000, "mask not back at rest (frame %d) at %.0f Hz", framesToRest, fs);

            PsychoModel fresh;
            fresh.prepare (fs, n, hop, t);
            for (int f = 0; f < 1500; ++f)
                maskOf (fresh, silence);

            const auto probe = framesOf (programme (fs, n, hop, 12, 77), n, hop);
            CHECK_MSG (sameMasks (masksOf (m, probe), masksOf (fresh, probe)), "history left a trace in the state at %.0f Hz", fs);
        }

    // Tuning values that make no sense still give a usable model.
    {
        PsychoTuning t;
        t.bandsPerBark = std::numeric_limits<float>::quiet_NaN();
        t.lowestHz = -5.0f;
        t.highestHz = 1.0e9f;
        t.forwardMaskMinSec = 0.0f;
        t.forwardMask100HzSec = 0.0f;
        t.onsetBonusDb = std::numeric_limits<float>::quiet_NaN();
        t.tonalityDb = std::numeric_limits<float>::infinity();
        t.noiseBonusDb = 2.0f;
        t.onsetSec = 0.0f;
        t.tonalitySmoothSec = -1.0f;
        t.tonalityToneFlatnessDb = 5.0f;
        PsychoModel m;
        m.prepare (48000.0, 2048, 512, t);
        CHECK (m.numBands() > 0);
        bool finite = true;
        for (uint32_t f = 0; f < 6; ++f)
            finite = finite && allFiniteAndPositive (maskOf (m, f % 2 ? silentSpectrum (2048) : randomSpectrum (2048, f)));
        CHECK (finite);
    }
}

//----------------------------------------------------------------------------------------------

void testNoAllocation()
{
    for (bool refinements : { false, true })
    {
        const int n = 2048;
        PsychoModel m;
        m.prepare (48000.0, n, 512, refinements ? refinedTuning() : PsychoTuning());
        Bands out (sz (m.numBands()));
        const Spectrum spectra[] = { silentSpectrum (n), randomSpectrum (n, 1), loudSpectrum (n), silentSpectrum (n) };

        AllocGuard guard;
        for (int f = 0; f < 40; ++f)
        {
            m.maskingThreshold (spectra[f % 4].data(), out.data());
            m.groupToBands (spectra[(f + 1) % 4].data(), out.data());
        }
        m.reset();
        CHECK (guard.count() == 0);
    }
}

//----------------------------------------------------------------------------------------------

/** Microseconds per call, best of a few runs. */
template <class Fn> double microsecondsPerCall (int calls, Fn&& fn)
{
    double best = 1.0e9;
    for (int run = 0; run < 5; ++run)
    {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < calls; ++i)
            fn (i);
        const std::chrono::duration<double, std::micro> took = std::chrono::steady_clock::now() - start;
        best = std::min (best, took.count() / calls);
    }
    return best;
}

void reportSpeed()
{
    const double fs = 48000.0;
    const int n = 2048, hop = 512;
    const auto frames = framesOf (testutil::noise (n + 15 * hop, 12, 0.5f), n, hop);    // loud: long upper skirts
    const int numFrames = static_cast<int> (frames.size());
    float sink = 0.0f;

    for (bool refinements : { false, true })
    {
        PsychoModel m;
        m.prepare (fs, n, hop, refinements ? refinedTuning() : PsychoTuning());
        Bands out (sz (m.numBands()));

        const double mask = microsecondsPerCall (2000, [&] (int i)
        {
            m.maskingThreshold (frames[sz (i % numFrames)].data(), out.data());
            sink += out[10];
        });
        const double group = microsecondsPerCall (2000, [&] (int i)
        {
            m.groupToBands (frames[sz (i % numFrames)].data(), out.data());
            sink += out[10];
        });

        std::printf ("  fs 48000, N 2048, %s: maskingThreshold %.2f us per frame, groupToBands %.2f us per frame\n",
                     refinements ? "refinements on " : "refinements off", mask, group);
    }

    CHECK (std::isfinite (sink));
}

} // namespace

int main()
{
    testBandLayout();
    testEarWeighting();
    testGrouping();
    testAgainstReference();
    testSilence();
    testSineMask();
    testForwardMasking();
    testLevelScaling();
    testRefinementsOffIsPlain();
    testTonality();
    testOnsets();
    testStreamingAndDeterminism();
    testIndependentInstances();
    testNoDelay();
    testRobustness();
    testNoAllocation();
    reportSpeed();

    return testutil::finish ("test_psycho");
}

#endif // LUFSMAXX_TEST_PSYCHO_PLAIN_TU
