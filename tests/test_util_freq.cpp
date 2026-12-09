// Tests for the frequency-domain primitives: RealFft, the window functions and Oversampler4x.
//
// Expected values never come from the code under test. They come from closed forms, or from
// the defining formula evaluated the slow way in double precision inside this file: a direct
// DFT, the integral that defines the Bessel function, and multirate filtering written out
// sample by sample.

#include "TestUtil.h"

#include <algorithm>
#include <chrono>
#include <complex>
#include <initializer_list>

#include "lufsmaxx/util/Fft.h"
#include "lufsmaxx/util/Oversampler.h"
#include "lufsmaxx/util/Window.h"

using namespace lufsmaxx;

namespace {

using Complex = std::complex<double>;

constexpr double kPiRef = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPiRef;

// Timing numbers only mean something in an optimised build without sanitizers.
#if defined(__has_feature)
 #if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
  #define LUFSMAXX_TEST_SANITIZED 1
 #endif
#endif
#if defined(__SANITIZE_ADDRESS__)
 #define LUFSMAXX_TEST_SANITIZED 1
#endif
#if defined(__OPTIMIZE__) && ! defined(LUFSMAXX_TEST_SANITIZED)
constexpr bool kTimingIsMeaningful = true;
#else
constexpr bool kTimingIsMeaningful = false;
#endif

constexpr double kSampleRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };

double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

//==============================================================================
// References
//==============================================================================

/** cos and sin of 2 pi i / n, so that the reference DFT does not call cos and sin n^2 times. */
struct UnitCircle
{
    explicit UnitCircle (int n) : c (static_cast<size_t> (n)), s (static_cast<size_t> (n))
    {
        for (int i = 0; i < n; ++i)
        {
            c[static_cast<size_t> (i)] = std::cos (kTwoPi * i / n);
            s[static_cast<size_t> (i)] = std::sin (kTwoPi * i / n);
        }
    }
    std::vector<double> c, s;
};

/** One bin of the DFT, X[k] = sum x[n] e^{-j 2 pi k n / N}, straight from the definition. */
Complex dftBin (const std::vector<float>& x, int k, const UnitCircle& circle)
{
    const int n = static_cast<int> (x.size());
    double re = 0.0, im = 0.0;
    int phase = 0;      // (k * i) mod n
    for (int i = 0; i < n; ++i)
    {
        re += static_cast<double> (x[static_cast<size_t> (i)]) * circle.c[static_cast<size_t> (phase)];
        im -= static_cast<double> (x[static_cast<size_t> (i)]) * circle.s[static_cast<size_t> (phase)];
        phase += k;
        if (phase >= n) phase -= n;
    }
    return { re, im };
}

/** I0 from its integral definition, (1 / 2 pi) * integral over one period of exp (x cos t).
    The integrand is smooth and periodic, so equally spaced samples converge extremely fast.
    Compensated summation keeps the rounding error of the sum itself out of the result. */
double refBesselI0 (double x)
{
    const int steps = 4096;
    double sum = 0.0, lost = 0.0;
    for (int i = 0; i < steps; ++i)
    {
        const double term = std::exp (x * std::cos (kTwoPi * i / steps)) - lost;
        const double next = sum + term;
        lost = (next - sum) - term;
        sum = next;
    }
    return sum / steps;
}

/** Kaiser's published beta formula, restated here so that the reference filters below do not
    depend on the library's version of it. */
double refKaiserBeta (double attenuationDb)
{
    if (attenuationDb > 50.0) return 0.1102 * (attenuationDb - 8.7);
    if (attenuationDb >= 21.0) return 0.5842 * std::pow (attenuationDb - 21.0, 0.4) + 0.07886 * (attenuationDb - 21.0);
    return 0.0;
}

double refKaiser (double position, double beta)     // position -1 .. 1
{
    return refBesselI0 (beta * std::sqrt (std::max (0.0, 1.0 - position * position))) / refBesselI0 (beta);
}

/** Frequency response of an FIR at omega radians per sample. */
Complex dtft (const std::vector<double>& h, double omega)
{
    Complex sum = 0.0;
    for (size_t n = 0; n < h.size(); ++n)
        sum += h[n] * std::polar (1.0, -omega * static_cast<double> (n));
    return sum;
}

std::vector<double> toDouble (const std::vector<float>& x) { return std::vector<double> (x.begin(), x.end()); }

/** Largest |a[i] - b[i]|. */
double maxDiff (const std::vector<float>& a, const std::vector<double>& b)
{
    double m = (a.size() == b.size()) ? 0.0 : 1e300;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        m = std::max (m, std::abs (static_cast<double> (a[i]) - b[i]));
    return m;
}

struct SineFit { double amplitude = 0.0, phase = 0.0; };

/** Least-squares fit of amplitude * sin (omega * i + phase) to x[first .. first + count), with
    i the index into x. Exact for a pure sine of any frequency, no whole number of cycles needed. */
SineFit fitSine (const std::vector<float>& x, int first, int count, double omega)
{
    double cc = 0.0, cs = 0.0, ss = 0.0, xc = 0.0, xs = 0.0;
    for (int i = first; i < first + count; ++i)
    {
        const double c = std::cos (omega * i), s = std::sin (omega * i);
        const double v = static_cast<double> (x[static_cast<size_t> (i)]);
        cc += c * c; cs += c * s; ss += s * s; xc += v * c; xs += v * s;
    }
    const double det = cc * ss - cs * cs;
    const double a = (xc * ss - xs * cs) / det;     // cosine part
    const double b = (xs * cc - xc * cs) / det;     // sine part
    return { std::hypot (a, b), std::atan2 (a, b) };
}

double wrapPhase (double p)
{
    while (p > kPiRef) p -= kTwoPi;
    while (p < -kPiRef) p += kTwoPi;
    return p;
}

//==============================================================================
// RealFft
//==============================================================================

struct Spectrum { std::vector<float> re, im; };

Spectrum forwardOf (RealFft& fft, const std::vector<float>& x)
{
    const size_t bins = static_cast<size_t> (fft.size() / 2 + 1);
    Spectrum s { std::vector<float> (bins), std::vector<float> (bins) };
    fft.forward (x.data(), s.re.data(), s.im.data());
    return s;
}

std::vector<float> inverseOf (RealFft& fft, const Spectrum& s)
{
    std::vector<float> x (static_cast<size_t> (fft.size()));
    fft.inverse (s.re.data(), s.im.data(), x.data());
    return x;
}

Complex bin (const Spectrum& s, int k) { return { static_cast<double> (s.re[static_cast<size_t> (k)]), static_cast<double> (s.im[static_cast<size_t> (k)]) }; }

void testFftAgainstDirectDft()
{
    double worst = 0.0;
    for (int n = RealFft::kMinSize; n <= 4096; n *= 2)
    {
        RealFft fft;
        fft.prepare (n);
        CHECK (fft.size() == n);
        const UnitCircle circle (n);

        for (uint32_t seed = 1; seed <= 2; ++seed)
        {
            const auto x = testutil::noise (n, seed * 1000u + static_cast<uint32_t> (n));
            const Spectrum got = forwardOf (fft, x);

            double maxErr = 0.0, maxMag = 0.0;
            for (int k = 0; k <= n / 2; ++k)
            {
                const Complex want = dftBin (x, k, circle);
                maxErr = std::max (maxErr, std::abs (want - bin (got, k)));
                maxMag = std::max (maxMag, std::abs (want));
            }
            CHECK_MSG (maxErr <= 1e-5 * maxMag, "N=%d seed=%u: error %.3g, max|X| %.3g", n, seed, maxErr, maxMag);
            worst = std::max (worst, maxErr / maxMag);

            // A real signal has a real spectrum at DC and at Nyquist.
            CHECK (got.im[0] == 0.0f);
            CHECK (got.im[static_cast<size_t> (n / 2)] == 0.0f);
        }
    }
    std::printf ("  RealFft forward against a direct DFT, N = 16 .. 4096: worst error %.2e of max|X| (limit 1e-5)\n", worst);
}

void testFftLargeSizes()
{
    // A full direct DFT is too slow here, so: a spread of single bins, the energy theorem
    // (which involves every bin), and the round trip.
    for (int n = 8192; n <= RealFft::kMaxSize; n *= 2)
    {
        RealFft fft;
        fft.prepare (n);
        CHECK (fft.size() == n);
        const UnitCircle circle (n);
        const auto x = testutil::noise (n, static_cast<uint32_t> (n) + 7u);
        const Spectrum got = forwardOf (fft, x);

        double energy = 0.0;
        for (float v : x) energy += static_cast<double> (v) * static_cast<double> (v);

        std::vector<int> bins = { 0, 1, 2, 3, n / 8 - 1, n / 8, n / 4 - 1, n / 4, n / 4 + 1, n / 2 - 2, n / 2 - 1, n / 2 };
        std::mt19937 rng (static_cast<uint32_t> (n));
        for (int i = 0; i < 48; ++i)
            bins.push_back (static_cast<int> (rng() % static_cast<uint32_t> (n / 2 + 1)));

        // max|X| is at least the RMS over the bins, sqrt (energy): a stricter limit than asked for.
        double maxErr = 0.0;
        for (int k : bins)
            maxErr = std::max (maxErr, std::abs (dftBin (x, k, circle) - bin (got, k)));
        CHECK_MSG (maxErr <= 1e-5 * std::sqrt (energy), "N=%d: error %.3g against rms|X| %.3g", n, maxErr, std::sqrt (energy));

        double spectral = std::norm (bin (got, 0)) + std::norm (bin (got, n / 2));
        for (int k = 1; k < n / 2; ++k)
            spectral += 2.0 * std::norm (bin (got, k));
        CHECK_NEAR (spectral / n, energy, 1e-5 * energy);

        const auto back = inverseOf (fft, got);
        CHECK_MSG (maxDiff (back, toDouble (x)) < 1e-5, "N=%d round trip error %.3g", n, maxDiff (back, toDouble (x)));
    }
}

void testFftKnownSignals()
{
    for (int n = RealFft::kMinSize; n <= RealFft::kMaxSize; n *= 2)
    {
        RealFft fft;
        fft.prepare (n);
        const size_t len = static_cast<size_t> (n);

        // A unit impulse at p has the spectrum e^{-j 2 pi k p / N}.
        for (int p : { 0, 1, 5, n / 2 - 1, n / 2, n - 1 })
        {
            std::vector<float> x (len, 0.0f);
            x[static_cast<size_t> (p)] = 1.0f;
            const Spectrum got = forwardOf (fft, x);
            double maxErr = 0.0;
            for (int k = 0; k <= n / 2; ++k)
                maxErr = std::max (maxErr, std::abs (std::polar (1.0, -kTwoPi * (static_cast<double> (k) * p / n)) - bin (got, k)));
            CHECK_MSG (maxErr < 2e-6, "N=%d impulse at %d: error %.3g", n, p, maxErr);
        }

        // amp * cos (2 pi b i / N + phi) puts (N amp / 2) e^{j phi} into bin b and nothing anywhere else.
        const double amp = 0.75, phi = 0.9;
        for (int b : { 1, 3, n / 4, n / 2 - 1 })
        {
            std::vector<float> x (len);
            for (int i = 0; i < n; ++i)
                x[static_cast<size_t> (i)] = static_cast<float> (amp * std::cos (kTwoPi * (static_cast<double> (b) * i / n) + phi));
            const Spectrum got = forwardOf (fft, x);
            const double peak = 0.5 * n * amp;
            double maxErr = 0.0;
            for (int k = 0; k <= n / 2; ++k)
                maxErr = std::max (maxErr, std::abs ((k == b ? std::polar (peak, phi) : Complex (0.0)) - bin (got, k)));
            CHECK_MSG (maxErr <= 1e-5 * peak, "N=%d cosine in bin %d: error %.3g of %.3g", n, b, maxErr, peak);
        }

        // DC and the alternating sequence each fill exactly one real bin.
        {
            const Spectrum dc = forwardOf (fft, std::vector<float> (len, 0.25f));
            std::vector<float> alt (len);
            for (int i = 0; i < n; ++i) alt[static_cast<size_t> (i)] = (i % 2 == 0) ? 0.25f : -0.25f;
            const Spectrum ny = forwardOf (fft, alt);
            double maxErr = 0.0;
            for (int k = 0; k <= n / 2; ++k)
            {
                maxErr = std::max (maxErr, std::abs (Complex (k == 0 ? 0.25 * n : 0.0) - bin (dc, k)));
                maxErr = std::max (maxErr, std::abs (Complex (k == n / 2 ? 0.25 * n : 0.0) - bin (ny, k)));
            }
            CHECK_MSG (maxErr <= 1e-5 * 0.25 * n, "N=%d DC / Nyquist: error %.3g", n, maxErr);
        }
    }
}

void testFftInverse()
{
    for (int n = RealFft::kMinSize; n <= RealFft::kMaxSize; n *= 2)
    {
        RealFft fft;
        fft.prepare (n);
        const size_t bins = static_cast<size_t> (n / 2 + 1);

        // A single bin b holding (N amp / 2) e^{j phi} is the cosine amp * cos (2 pi b i / N + phi).
        // This checks the inverse on its own, without going through forward().
        const double amp = 0.6, phi = -1.1;
        for (int b : { 1, 2, n / 4, n / 2 - 1 })
        {
            Spectrum s { std::vector<float> (bins, 0.0f), std::vector<float> (bins, 0.0f) };
            s.re[static_cast<size_t> (b)] = static_cast<float> (0.5 * n * amp * std::cos (phi));
            s.im[static_cast<size_t> (b)] = static_cast<float> (0.5 * n * amp * std::sin (phi));
            const auto x = inverseOf (fft, s);
            double maxErr = 0.0;
            for (int i = 0; i < n; ++i)
                maxErr = std::max (maxErr, std::abs (amp * std::cos (kTwoPi * (static_cast<double> (b) * i / n) + phi) - static_cast<double> (x[static_cast<size_t> (i)])));
            CHECK_MSG (maxErr < 1e-5, "N=%d inverse of bin %d: error %.3g", n, b, maxErr);
        }

        // DC bin -> constant, Nyquist bin -> alternating sign. Whatever is in im[0] and
        // im[N/2] must not matter: a real signal cannot have an imaginary part there.
        {
            Spectrum s { std::vector<float> (bins, 0.0f), std::vector<float> (bins, 0.0f) };
            s.re[0] = static_cast<float> (0.5 * n);
            s.re[bins - 1] = static_cast<float> (0.25 * n);
            s.im[0] = 123.0f;
            s.im[bins - 1] = -77.0f;
            const auto x = inverseOf (fft, s);
            double maxErr = 0.0;
            for (int i = 0; i < n; ++i)
                maxErr = std::max (maxErr, std::abs ((0.5 + (i % 2 == 0 ? 0.25 : -0.25)) - static_cast<double> (x[static_cast<size_t> (i)])));
            CHECK_MSG (maxErr < 1e-5, "N=%d inverse of DC + Nyquist: error %.3g", n, maxErr);
        }

        // Round trips in both directions.
        {
            const auto x = testutil::noise (n, 99u + static_cast<uint32_t> (n));
            const Spectrum s = forwardOf (fft, x);
            const auto back = inverseOf (fft, s);
            CHECK_MSG (maxDiff (back, toDouble (x)) < 1e-5, "N=%d inverse (forward (x)): error %.3g", n, maxDiff (back, toDouble (x)));

            Spectrum r { testutil::noise (n / 2 + 1, 5u + static_cast<uint32_t> (n)), testutil::noise (n / 2 + 1, 6u + static_cast<uint32_t> (n)) };
            r.im[0] = 0.0f;
            r.im[bins - 1] = 0.0f;
            const Spectrum again = forwardOf (fft, inverseOf (fft, r));
            double maxErr = 0.0;
            for (int k = 0; k <= n / 2; ++k)
                maxErr = std::max (maxErr, std::abs (bin (r, k) - bin (again, k)));
            CHECK_MSG (maxErr < 1e-5, "N=%d forward (inverse (X)): error %.3g", n, maxErr);
        }
    }
}

void testFftBuffersAndState()
{
    const int n = 256;
    RealFft fft;
    fft.prepare (n);

    // Writes stay inside N/2 + 1 bins and N samples: guard values on both sides survive.
    {
        const float guard = 12345.0f;
        const size_t pad = 8, bins = static_cast<size_t> (n / 2 + 1);
        std::vector<float> re (bins + 2 * pad, guard), im (bins + 2 * pad, guard), time (static_cast<size_t> (n) + 2 * pad, guard);
        const auto x = testutil::noise (n, 3);
        fft.forward (x.data(), re.data() + pad, im.data() + pad);
        fft.inverse (re.data() + pad, im.data() + pad, time.data() + pad);
        bool intact = true;
        for (size_t i = 0; i < pad; ++i)
            intact = intact && re[i] == guard && im[i] == guard && time[i] == guard
                            && re[pad + bins + i] == guard && im[pad + bins + i] == guard && time[pad + static_cast<size_t> (n) + i] == guard;
        CHECK (intact);
        bool written = true;
        for (size_t i = 0; i < bins; ++i) written = written && re[pad + i] != guard && im[pad + i] != guard;
        CHECK (written);
    }

    // No memory between calls: the same input gives the same bits, whatever ran in between.
    {
        const auto x = testutil::noise (n, 11), other = testutil::noise (n, 12);
        const Spectrum first = forwardOf (fft, x);
        const Spectrum mid = forwardOf (fft, other);
        (void) inverseOf (fft, mid);
        const Spectrum second = forwardOf (fft, x);
        CHECK (testutil::identical (first.re, second.re) && testutil::identical (first.im, second.im));
        const auto t1 = inverseOf (fft, first);
        (void) forwardOf (fft, other);
        const auto t2 = inverseOf (fft, first);
        CHECK (testutil::identical (t1, t2));
    }

    // Silence gives exact silence; huge input stays finite and accurate.
    {
        const std::vector<float> zeros (static_cast<size_t> (n), 0.0f);
        const Spectrum s = forwardOf (fft, zeros);
        CHECK (testutil::maxAbs (s.re) == 0.0 && testutil::maxAbs (s.im) == 0.0);
        CHECK (testutil::maxAbs (inverseOf (fft, s)) == 0.0);

        const auto big = testutil::noise (n, 21, 1.0e6f);
        const Spectrum b = forwardOf (fft, big);
        const UnitCircle circle (n);
        double maxErr = 0.0, maxMag = 0.0;
        bool finite = true;
        for (int k = 0; k <= n / 2; ++k)
        {
            finite = finite && std::isfinite (b.re[static_cast<size_t> (k)]) && std::isfinite (b.im[static_cast<size_t> (k)]);
            const Complex want = dftBin (big, k, circle);
            maxErr = std::max (maxErr, std::abs (want - bin (b, k)));
            maxMag = std::max (maxMag, std::abs (want));
        }
        CHECK (finite);
        CHECK (maxErr <= 1e-5 * maxMag);
        const auto back = inverseOf (fft, b);
        CHECK (maxDiff (back, toDouble (big)) < 1e-5 * 1.0e6);
    }

    // The largest size with the largest input: still finite.
    {
        RealFft bigFft;
        bigFft.prepare (RealFft::kMaxSize);
        const std::vector<float> full (static_cast<size_t> (RealFft::kMaxSize), 1.0e6f);
        const Spectrum s = forwardOf (bigFft, full);
        CHECK_NEAR (static_cast<double> (s.re[0]), 1.0e6 * RealFft::kMaxSize, 1e-5 * 1.0e6 * RealFft::kMaxSize);
        bool finite = true;
        for (size_t k = 0; k < s.re.size(); ++k) finite = finite && std::isfinite (s.re[k]) && std::isfinite (s.im[k]);
        CHECK (finite);
    }
}

void testFftSizeHandling()
{
    RealFft fft;
    CHECK (fft.size() == 0);

    // Before prepare() the calls do nothing rather than touch memory.
    {
        float t[4] = { 1, 2, 3, 4 }, re[4] = { 9, 9, 9, 9 }, im[4] = { 9, 9, 9, 9 };
        fft.forward (t, re, im);
        fft.inverse (re, im, t);
        CHECK (re[0] == 9.0f && im[0] == 9.0f && t[0] == 1.0f);
    }

    fft.prepare (1000);     CHECK (fft.size() == 1024);
    fft.prepare (1);        CHECK (fft.size() == RealFft::kMinSize);
    fft.prepare (0);        CHECK (fft.size() == RealFft::kMinSize);
    fft.prepare (-7);       CHECK (fft.size() == RealFft::kMinSize);
    fft.prepare (1 << 20);  CHECK (fft.size() == RealFft::kMaxSize);

    // Preparing again for another size rebuilds everything: big, then small, then in between.
    for (int n : { 4096, 64, 512, 32 })
    {
        fft.prepare (n);
        CHECK (fft.size() == n);
        const UnitCircle circle (n);
        const auto x = testutil::noise (n, static_cast<uint32_t> (n) + 40u);
        const Spectrum got = forwardOf (fft, x);
        double maxErr = 0.0, maxMag = 0.0;
        for (int k = 0; k <= n / 2; ++k)
        {
            const Complex want = dftBin (x, k, circle);
            maxErr = std::max (maxErr, std::abs (want - bin (got, k)));
            maxMag = std::max (maxMag, std::abs (want));
        }
        CHECK_MSG (maxErr <= 1e-5 * maxMag, "after re-prepare to N=%d: error %.3g", n, maxErr);
        CHECK (maxDiff (inverseOf (fft, got), toDouble (x)) < 1e-5);
    }
}

void testFftNoAllocation()
{
    for (int n : { 16, 32, 1024, 2048, 32768 })
    {
        RealFft fft;
        fft.prepare (n);
        const auto x = testutil::noise (n, 5);
        std::vector<float> re (static_cast<size_t> (n / 2 + 1)), im (static_cast<size_t> (n / 2 + 1)), back (static_cast<size_t> (n));
        testutil::AllocGuard guard;
        for (int i = 0; i < 3; ++i)
        {
            fft.forward (x.data(), re.data(), im.data());
            fft.inverse (re.data(), im.data(), back.data());
        }
        CHECK (guard.count() == 0);
    }
}

void reportFftSpeed()
{
    using Clock = std::chrono::steady_clock;
    for (int n : { 1024, 2048, 4096 })
    {
        RealFft fft;
        fft.prepare (n);
        auto x = testutil::noise (n, 77);
        std::vector<float> re (static_cast<size_t> (n / 2 + 1)), im (static_cast<size_t> (n / 2 + 1)), back (static_cast<size_t> (n));

        // Best of many short batches: the minimum is what the code costs, the rest is the machine being busy.
        const int batches = kTimingIsMeaningful ? 300 : 2;
        const int perBatch = kTimingIsMeaningful ? 200 : 2;
        double bestForward = 1e30, bestInverse = 1e30;
        float sink = 0.0f;
        for (int b = 0; b < batches; ++b)
        {
            auto t0 = Clock::now();
            for (int i = 0; i < perBatch; ++i)
            {
                x[static_cast<size_t> (i % n)] += 1.0e-6f;
                fft.forward (x.data(), re.data(), im.data());
                sink += re[1];
            }
            auto t1 = Clock::now();
            for (int i = 0; i < perBatch; ++i)
            {
                re[static_cast<size_t> (i % (n / 2))] += 1.0e-6f;
                fft.inverse (re.data(), im.data(), back.data());
                sink += back[1];
            }
            auto t2 = Clock::now();
            bestForward = std::min (bestForward, std::chrono::duration<double, std::micro> (t1 - t0).count() / perBatch);
            bestInverse = std::min (bestInverse, std::chrono::duration<double, std::micro> (t2 - t1).count() / perBatch);
        }
        std::printf ("  RealFft N = %4d: forward %.2f us, inverse %.2f us%s\n", n, bestForward, bestInverse,
                     kTimingIsMeaningful ? "" : "  (unoptimised or sanitizer build, not a measurement)");
        CHECK (std::isfinite (sink));
        if (kTimingIsMeaningful && n == 2048)
            CHECK_MSG (bestForward < 25.0, "forward N=2048 took %.2f us, aim is below 25 us", bestForward);
    }
}

//==============================================================================
// Window functions
//==============================================================================

void testBesselI0()
{
    CHECK (besselI0 (0.0) == 1.0);

    // Tabulated values.
    static const struct { double x, value; } known[] = {
        { 0.5, 1.0634833707413234 }, { 1.0, 1.2660658777520082 }, { 2.0, 2.279585302336067 },
        { 5.0, 27.239871823604442 }, { 10.0, 2815.716628466254 }, { 20.0, 43558282.559553534 },
        { 30.0, 781672297823.9775 } };
    for (const auto& k : known)
        CHECK_NEAR (besselI0 (k.x) / k.value, 1.0, 1e-12);

    // The integral definition, on a sweep over the whole specified range.
    double worst = 0.0;
    for (double x = 0.0; x <= 30.0; x += 0.173)
        worst = std::max (worst, std::abs (besselI0 (x) / refBesselI0 (x) - 1.0));
    worst = std::max (worst, std::abs (besselI0 (30.0) / refBesselI0 (30.0) - 1.0));
    CHECK_MSG (worst <= 1e-12, "worst relative error %.3g", worst);
    std::printf ("  besselI0 against its integral, |x| <= 30: worst relative error %.2e (limit 1e-12)\n", worst);

    // Even function, and still right well outside the specified range.
    CHECK (besselI0 (-7.3) == besselI0 (7.3));
    CHECK (besselI0 (-30.0) == besselI0 (30.0));
    CHECK_NEAR (besselI0 (100.0) / refBesselI0 (100.0), 1.0, 1e-11);
    CHECK (std::isfinite (besselI0 (600.0)));
}

void testKaiserFormulas()
{
    // Kaiser's beta formula, evaluated by hand: 0 below 21 dB, a power law up to 50 dB, linear above.
    CHECK (kaiserBetaForAttenuation (10.0) == 0.0);
    CHECK (kaiserBetaForAttenuation (20.99) == 0.0);
    CHECK_NEAR (kaiserBetaForAttenuation (21.0), 0.0, 1e-12);
    CHECK_NEAR (kaiserBetaForAttenuation (30.0), 2.1166248611409806, 1e-12);
    CHECK_NEAR (kaiserBetaForAttenuation (40.0), 3.3953210522614574, 1e-12);
    CHECK_NEAR (kaiserBetaForAttenuation (50.0), 4.533514120981248, 1e-12);
    CHECK_NEAR (kaiserBetaForAttenuation (60.0), 5.65326, 1e-12);
    CHECK_NEAR (kaiserBetaForAttenuation (80.0), 7.85726, 1e-12);
    CHECK_NEAR (kaiserBetaForAttenuation (100.0), 10.06126, 1e-12);
    bool monotonic = true;
    for (double a = 0.0; a < 140.0; a += 0.25)
        monotonic = monotonic && kaiserBetaForAttenuation (a + 0.25) >= kaiserBetaForAttenuation (a);
    CHECK (monotonic);

    // Kaiser's length estimate, taps = (A - 7.95) / (14.36 * width in cycles) + 1, rounded up.
    CHECK (kaiserLengthEstimate (60.0, 0.2 * kPiRef) == 38);    // 37.25: the classic textbook example
    CHECK (kaiserLengthEstimate (80.0, 0.5) == 65);             // 64.05
    CHECK (kaiserLengthEstimate (40.0, 0.1 * kPiRef) == 46);    // 45.64
    CHECK (kaiserLengthEstimate (100.0, 0.05 * kPiRef) == 258); // 257.41
    CHECK (kaiserLengthEstimate (80.0, 0.0) == 1);
    CHECK (kaiserLengthEstimate (80.0, -1.0) == 1);
    CHECK (kaiserLengthEstimate (5.0, 1.0) == 1);
    // Narrower transition or more attenuation never needs fewer taps.
    CHECK (kaiserLengthEstimate (80.0, 0.1) > kaiserLengthEstimate (80.0, 0.2));
    CHECK (kaiserLengthEstimate (90.0, 0.2) > kaiserLengthEstimate (70.0, 0.2));
}

void testKaiserDesignsMeetTheirSpec()
{
    // What the two formulas are for: a filter designed with the estimated length and beta
    // really has the requested ripple over the requested transition width.
    //
    // Kaiser's promise is about the windowed ideal response itself: it stays within delta of 1
    // in the pass band and within delta of 0 in the stop band, A = -20 log10 (delta). The
    // length estimate is good to a tap or two, which for the short filters here is worth up to
    // about 2 dB, so that much slack is allowed.
    //
    // designLowpassKaiser() then rescales the taps to add up to exactly 1. That moves the
    // whole pass band by the ripple the windowed response had at DC, so the delivered filter
    // can be off by up to twice delta there (exactly: 2 delta / (1 - delta)). Both statements
    // are checked: the first with the rescaling undone, using the sum of the defining formula
    // worked out here, the second on the taps as delivered.
    const double slackDb = 2.0;
    double worstStop = -1e9, worstPass = -1e9, worstDelivered = -1e9;
    // Half-band cutoffs (where pass and stop band mirror each other) and others (where they do not).
    static const struct { double attenDb, widthOverPi, cutoff; } specs[] = {
        { 40.0, 0.2, 0.25 }, { 60.0, 0.1, 0.25 }, { 60.0, 0.2, 0.25 }, { 80.0, 0.1, 0.25 }, { 80.0, 0.3, 0.25 }, { 100.0, 0.2, 0.25 },
        { 40.0, 0.2, 0.15 }, { 60.0, 0.1, 0.10 }, { 60.0, 0.2, 0.30 }, { 80.0, 0.1, 0.35 }, { 80.0, 0.3, 0.20 }, { 100.0, 0.2, 0.18 },
        { 70.0, 0.25, 0.20 }, { 90.0, 0.12, 0.12 } };
    for (const auto& spec : specs)
    {
        const double width = spec.widthOverPi * kPiRef;
        const int taps = kaiserLengthEstimate (spec.attenDb, width) | 1;
        const int centre = (taps - 1) / 2;
        std::vector<float> h (static_cast<size_t> (taps));
        designLowpassKaiser (h.data(), taps, spec.cutoff, kaiserBetaForAttenuation (spec.attenDb));
        const auto hd = toDouble (h);

        // Sum of the windowed ideal response before any rescaling, from the defining formula.
        const double beta = refKaiserBeta (spec.attenDb);
        double idealSum = 0.0;
        for (int n = 0; n < taps; ++n)
        {
            const int d = n - centre;
            const double ideal = (d == 0) ? 2.0 * spec.cutoff : std::sin (kTwoPi * spec.cutoff * d) / (kPiRef * d);
            idealSum += ideal * refKaiser (static_cast<double> (d) / centre, beta);
        }

        const double passEdge = kTwoPi * spec.cutoff - 0.5 * width, stopEdge = kTwoPi * spec.cutoff + 0.5 * width;
        double stopPeak = 0.0, passError = 0.0, deliveredPassError = 0.0;
        const int grid = 1500;
        for (int i = 0; i <= grid; ++i)
        {
            stopPeak = std::max (stopPeak, idealSum * std::abs (dtft (hd, stopEdge + (kPiRef - stopEdge) * i / grid)));
            const double pass = std::abs (dtft (hd, passEdge * i / grid));
            passError = std::max (passError, std::abs (idealSum * pass - 1.0));
            deliveredPassError = std::max (deliveredPassError, std::abs (pass - 1.0));
        }
        const double limit = dbToGain (-(spec.attenDb - slackDb));
        CHECK_MSG (stopPeak <= limit, "%.0f dB over %.2f pi at %.2f with %d taps: stopband only %.2f dB",
                   spec.attenDb, spec.widthOverPi, spec.cutoff, taps, -testutil::toDb (stopPeak));
        CHECK_MSG (passError <= limit, "%.0f dB over %.2f pi at %.2f with %d taps: passband ripple %.2f dB",
                   spec.attenDb, spec.widthOverPi, spec.cutoff, taps, -testutil::toDb (passError));
        CHECK_MSG (deliveredPassError <= 2.0 * limit / (1.0 - limit), "%.0f dB over %.2f pi at %.2f with %d taps: passband error of the unity-gain taps %.2f dB",
                   spec.attenDb, spec.widthOverPi, spec.cutoff, taps, -testutil::toDb (deliveredPassError));
        // Unity gain at DC is what the rescaling is for.
        CHECK_NEAR (std::abs (dtft (hd, 0.0)), 1.0, 1e-6);

        worstStop = std::max (worstStop, spec.attenDb + testutil::toDb (stopPeak));
        worstPass = std::max (worstPass, spec.attenDb + testutil::toDb (passError));
        worstDelivered = std::max (worstDelivered, spec.attenDb + testutil::toDb (deliveredPassError));
    }
    std::printf ("  Kaiser designs: worst shortfall against the requested attenuation: stopband %.2f dB, passband %.2f dB (allowed %.1f);"
                 " passband of the unity-gain taps %.2f dB (allowed %.1f)\n",
                 worstStop, worstPass, slackDb, worstDelivered, slackDb + 6.02);
}

void testKaiserWindow()
{
    const double beta = 7.85726;

    {
        const int length = 65, centre = 32;
        const float guard = 55.0f;
        std::vector<float> w (static_cast<size_t> (length) + 2, guard);
        kaiserWindow (w.data() + 1, length, beta);
        CHECK (w.front() == guard && w.back() == guard);
        w.erase (w.begin());
        w.pop_back();

        CHECK (w[static_cast<size_t> (centre)] == 1.0f);
        bool symmetric = true, rising = true;
        double maxErr = 0.0;
        for (int n = 0; n < length; ++n)
        {
            symmetric = symmetric && w[static_cast<size_t> (n)] == w[static_cast<size_t> (length - 1 - n)];
            if (n > 0 && n <= centre) rising = rising && w[static_cast<size_t> (n)] > w[static_cast<size_t> (n - 1)];
            maxErr = std::max (maxErr, std::abs (refKaiser (static_cast<double> (n - centre) / centre, beta) - static_cast<double> (w[static_cast<size_t> (n)])));
        }
        CHECK (symmetric);
        CHECK (rising);
        CHECK_MSG (maxErr < 1e-7, "error against the reference window %.3g", maxErr);
        CHECK_NEAR (static_cast<double> (w[0]), 1.0 / refBesselI0 (beta), 1e-9);    // the ends are I0 (0) / I0 (beta)
    }

    {
        // Even length: no centre sample, the two middle ones are equal and just below 1.
        const int length = 64;
        std::vector<float> w (static_cast<size_t> (length));
        kaiserWindow (w.data(), length, beta);
        bool symmetric = true;
        double maxErr = 0.0;
        for (int n = 0; n < length; ++n)
        {
            symmetric = symmetric && w[static_cast<size_t> (n)] == w[static_cast<size_t> (length - 1 - n)];
            maxErr = std::max (maxErr, std::abs (refKaiser ((2.0 * n - (length - 1)) / (length - 1), beta) - static_cast<double> (w[static_cast<size_t> (n)])));
        }
        CHECK (symmetric);
        CHECK (maxErr < 1e-7);
        CHECK (w[31] == w[32] && w[31] < 1.0f && w[31] > 0.99f);
    }

    {
        // beta 0 is the rectangular window; one sample is just its centre.
        std::vector<float> w (17, 0.0f);
        kaiserWindow (w.data(), 17, 0.0);
        bool allOne = true;
        for (float v : w) allOne = allOne && v == 1.0f;
        CHECK (allOne);
        float one = 0.0f;
        kaiserWindow (&one, 1, beta);
        CHECK (one == 1.0f);
    }
}

void testHannWindow()
{
    for (int length : { 7, 512, 2048 })
    {
        const float guard = 55.0f;
        std::vector<float> w (static_cast<size_t> (length) + 2, guard);
        hannWindowPeriodic (w.data() + 1, length);
        CHECK (w.front() == guard && w.back() == guard);
        w.erase (w.begin());
        w.pop_back();

        double maxErr = 0.0, sum = 0.0;
        for (int n = 0; n < length; ++n)
        {
            maxErr = std::max (maxErr, std::abs ((0.5 - 0.5 * std::cos (kTwoPi * n / length)) - static_cast<double> (w[static_cast<size_t> (n)])));
            sum += static_cast<double> (w[static_cast<size_t> (n)]);
        }
        CHECK (maxErr < 1e-7);
        CHECK (w[0] == 0.0f);
        CHECK_NEAR (sum, 0.5 * length, 1e-4);      // the mean of a periodic Hann window is 1/2

        // Periodic, not symmetric: w[n] == w[length - n], so w[length - 1] equals w[1], not w[0].
        double maxAsym = 0.0;
        for (int n = 1; n < length; ++n)
            maxAsym = std::max (maxAsym, std::abs (static_cast<double> (w[static_cast<size_t> (n)]) - static_cast<double> (w[static_cast<size_t> (length - n)])));
        CHECK (maxAsym < 1e-6);
        CHECK (w[static_cast<size_t> (length - 1)] > 0.0f);

        if (length % 2 == 0)
        {
            CHECK (w[static_cast<size_t> (length / 2)] == 1.0f);
            // Half-overlapped copies add up to 1: what STFT overlap-add relies on.
            double maxOla = 0.0;
            for (int n = 0; n < length / 2; ++n)
                maxOla = std::max (maxOla, std::abs (static_cast<double> (w[static_cast<size_t> (n)]) + static_cast<double> (w[static_cast<size_t> (n + length / 2)]) - 1.0));
            CHECK (maxOla < 1e-6);
        }
    }
}

void testLowpassDesign()
{
    const double attenDb = 60.0;
    const double beta = refKaiserBeta (attenDb);

    {
        const int taps = 101, centre = 50;
        const double cutoff = 0.1;
        const float guard = 55.0f;
        std::vector<float> h (static_cast<size_t> (taps) + 2, guard);
        designLowpassKaiser (h.data() + 1, taps, cutoff, beta);
        CHECK (h.front() == guard && h.back() == guard);
        h.erase (h.begin());
        h.pop_back();
        const auto hd = toDouble (h);

        // The defining formula: ideal low-pass impulse response times the window, scaled to sum to 1.
        std::vector<double> ref (static_cast<size_t> (taps));
        double refSum = 0.0;
        for (int n = 0; n < taps; ++n)
        {
            const int d = n - centre;
            const double ideal = (d == 0) ? 2.0 * cutoff : std::sin (kTwoPi * cutoff * d) / (kPiRef * d);
            ref[static_cast<size_t> (n)] = ideal * refKaiser (static_cast<double> (d) / centre, beta);
            refSum += ref[static_cast<size_t> (n)];
        }
        for (auto& v : ref) v /= refSum;
        CHECK_MSG (maxDiff (h, ref) < 1e-7, "taps differ from the reference by %.3g", maxDiff (h, ref));

        double sum = 0.0, maxAsym = 0.0;
        for (int n = 0; n < taps; ++n)
        {
            sum += hd[static_cast<size_t> (n)];
            maxAsym = std::max (maxAsym, std::abs (hd[static_cast<size_t> (n)] - hd[static_cast<size_t> (taps - 1 - n)]));
        }
        CHECK_NEAR (sum, 1.0, 1e-6);
        CHECK (maxAsym < 1e-9);

        // Frequency response: half amplitude at the cutoff, flat below and quiet above the
        // transition band that Kaiser's relation predicts for this length (with 2 dB of slack).
        const double width = (attenDb - 7.95) / (2.285 * (taps - 1));
        const double limit = dbToGain (-(attenDb - 2.0));
        CHECK_NEAR (std::abs (dtft (hd, kTwoPi * cutoff)), 0.5, 0.01);
        double stopPeak = 0.0, passError = 0.0;
        for (int i = 0; i <= 1000; ++i)
        {
            const double passEdge = kTwoPi * cutoff - 0.5 * width, stopEdge = kTwoPi * cutoff + 0.5 * width;
            passError = std::max (passError, std::abs (std::abs (dtft (hd, passEdge * i / 1000.0)) - 1.0));
            stopPeak = std::max (stopPeak, std::abs (dtft (hd, stopEdge + (kPiRef - stopEdge) * i / 1000.0)));
        }
        CHECK_MSG (passError <= limit, "passband error %.2f dB", -testutil::toDb (passError));
        CHECK_MSG (stopPeak <= limit, "stopband %.2f dB", -testutil::toDb (stopPeak));
    }

    {
        // The gain argument scales everything; the taps add up to it.
        const int taps = 31;
        std::vector<float> unit (static_cast<size_t> (taps)), twice (static_cast<size_t> (taps)), half (static_cast<size_t> (taps));
        designLowpassKaiser (unit.data(), taps, 0.2, beta);
        designLowpassKaiser (twice.data(), taps, 0.2, beta, 2.0);
        designLowpassKaiser (half.data(), taps, 0.2, beta, 0.5);
        double sumTwice = 0.0, sumHalf = 0.0, maxErr = 0.0;
        for (size_t n = 0; n < unit.size(); ++n)
        {
            sumTwice += static_cast<double> (twice[n]);
            sumHalf += static_cast<double> (half[n]);
            maxErr = std::max (maxErr, std::abs (static_cast<double> (twice[n]) - 2.0 * static_cast<double> (unit[n])));
            maxErr = std::max (maxErr, std::abs (static_cast<double> (half[n]) - 0.5 * static_cast<double> (unit[n])));
        }
        CHECK_NEAR (sumTwice, 2.0, 2e-6);
        CHECK_NEAR (sumHalf, 0.5, 1e-6);
        CHECK (maxErr < 1e-7);
    }

    {
        // Cutoff at a quarter of the sample rate is a half-band filter: every second tap
        // away from the centre vanishes and the centre is 1/2.
        const int taps = 63, centre = 31;
        std::vector<float> h (static_cast<size_t> (taps));
        designLowpassKaiser (h.data(), taps, 0.25, beta);
        double maxEven = 0.0;
        for (int n = 0; n < taps; ++n)
            if (n != centre && (n - centre) % 2 == 0)
                maxEven = std::max (maxEven, std::abs (static_cast<double> (h[static_cast<size_t> (n)])));
        CHECK (maxEven < 1e-9);
        CHECK_NEAR (static_cast<double> (h[static_cast<size_t> (centre)]), 0.5, 1e-3);
    }

    {
        // Even length: still symmetric and normalised (the delay is then half a sample off the grid).
        const int taps = 24;
        std::vector<float> h (static_cast<size_t> (taps));
        designLowpassKaiser (h.data(), taps, 0.15, beta);
        double sum = 0.0, maxAsym = 0.0;
        for (int n = 0; n < taps; ++n)
        {
            sum += static_cast<double> (h[static_cast<size_t> (n)]);
            maxAsym = std::max (maxAsym, std::abs (static_cast<double> (h[static_cast<size_t> (n)]) - static_cast<double> (h[static_cast<size_t> (taps - 1 - n)])));
        }
        CHECK_NEAR (sum, 1.0, 1e-6);
        CHECK (maxAsym < 1e-9);
    }

    {
        // Degenerate requests do not produce NaN or write anything unexpected.
        std::vector<float> h (9, 55.0f);
        designLowpassKaiser (h.data(), 9, 0.0, beta);
        bool allZero = true;
        for (float v : h) allZero = allZero && v == 0.0f;
        CHECK (allZero);
        std::vector<float> untouched (4, 55.0f);
        designLowpassKaiser (untouched.data(), 0, 0.25, beta);
        CHECK (untouched[0] == 55.0f);
        std::vector<float> wide (9, 55.0f);
        designLowpassKaiser (wide.data(), 9, 0.9, beta);    // clamps to 0.5: everything passes
        bool finite = true;
        for (float v : wide) finite = finite && std::isfinite (v);
        CHECK (finite);
    }

    {
        // The design functions write into the caller's buffers and need no heap.
        std::vector<float> h (63), w (64);
        testutil::AllocGuard guard;
        designLowpassKaiser (h.data(), 63, 0.25, beta);
        kaiserWindow (w.data(), 64, beta);
        hannWindowPeriodic (w.data(), 64);
        CHECK (guard.count() == 0);
    }
}

//==============================================================================
// Oversampler4x: reference built from the definitions
//==============================================================================

/** The half-band low-pass the Oversampler4x header describes, written out tap by tap:
    Kaiser-windowed sinc with cutoff 1/4, zeros at even distances from the centre, centre
    exactly 1/2, the remaining taps scaled to add up to the other 1/2. */
std::vector<double> refHalfband (int taps, double attenuationDb)
{
    const int centre = (taps - 1) / 2;
    const double beta = refKaiserBeta (attenuationDb);
    std::vector<double> h (static_cast<size_t> (taps), 0.0);
    double sideSum = 0.0;
    for (int k = 0; k < taps; ++k)
    {
        const int d = k - centre;
        if (d % 2 == 0)
            continue;
        h[static_cast<size_t> (k)] = std::sin (0.5 * kPiRef * d) / (kPiRef * d) * refKaiser (static_cast<double> (d) / centre, beta);
        sideSum += h[static_cast<size_t> (k)];
    }
    for (auto& v : h) v *= 0.5 / sideSum;
    h[static_cast<size_t> (centre)] = 0.5;
    return h;
}

/** 2x interpolation by the book: a zero after every sample, then the filter with gain 2. */
std::vector<double> refInterpolate2 (const std::vector<double>& x, const std::vector<double>& h)
{
    const int n = static_cast<int> (x.size()), taps = static_cast<int> (h.size());
    std::vector<double> v (static_cast<size_t> (2 * n), 0.0);
    for (int q = 0; q < 2 * n; ++q)
    {
        double sum = 0.0;
        for (int k = 0; k < taps; ++k)
        {
            const int i = q - k;
            if (i >= 0 && i % 2 == 0)
                sum += h[static_cast<size_t> (k)] * x[static_cast<size_t> (i / 2)];
        }
        v[static_cast<size_t> (q)] = 2.0 * sum;
    }
    return v;
}

/** 2x decimation by the book: the filter, then every second sample. */
std::vector<double> refDecimate2 (const std::vector<double>& v, const std::vector<double>& h)
{
    const int n = static_cast<int> (v.size()) / 2, taps = static_cast<int> (h.size());
    std::vector<double> y (static_cast<size_t> (n), 0.0);
    for (int m = 0; m < n; ++m)
    {
        double sum = 0.0;
        for (int k = 0; k < taps; ++k)
        {
            const int i = 2 * m - k;
            if (i >= 0)
                sum += h[static_cast<size_t> (k)] * v[static_cast<size_t> (i)];
        }
        y[static_cast<size_t> (m)] = sum;
    }
    return y;
}

std::vector<double> refDelay (const std::vector<double>& v, int samples)
{
    std::vector<double> y (v.size(), 0.0);
    for (size_t i = static_cast<size_t> (samples); i < v.size(); ++i)
        y[i] = v[i - static_cast<size_t> (samples)];
    return y;
}

struct OsConfig { int taps1, taps2; double attenDb; };

/** The reference oversampler: both directions in direct form, with the delay bookkeeping
    worked out from first principles. */
struct RefOversampler
{
    explicit RefOversampler (const OsConfig& c)
        : h1 (refHalfband (c.taps1, c.attenDb)), h2 (refHalfband (c.taps2, c.attenDb))
    {
        // Stage 1 delays by (taps1 - 1) / 2 samples at 2x, twice that at 4x; stage 2 by
        // (taps2 - 1) / 2 at 4x. Up and down each pass both. The 4x-rate padding is whatever
        // brings the total to a multiple of 4.
        upDelay4x = (c.taps1 - 1) + (c.taps2 - 1) / 2;
        pad4x = (4 - (2 * upDelay4x) % 4) % 4;
        latency = (2 * upDelay4x + pad4x) / 4;
    }

    std::vector<double> up (const std::vector<double>& x) const { return refInterpolate2 (refInterpolate2 (x, h1), h2); }
    std::vector<double> down (const std::vector<double>& v) const { return refDecimate2 (refDecimate2 (refDelay (v, pad4x), h2), h1); }

    std::vector<double> h1, h2;
    int upDelay4x = 0, pad4x = 0, latency = 0;
};

const OsConfig kDefaultOs { 63, 23, 80.0 };    // the SoftClip defaults

// Every combination of odd / even filter delay in both stages, short and long filters.
const OsConfig kOsConfigs[] = {
    { 63, 23, 80.0 }, { 31, 11, 60.0 }, { 65, 21, 80.0 }, { 61, 25, 70.0 }, { 63, 21, 80.0 }, { 65, 23, 80.0 },
    { 47, 17, 60.0 }, { 7, 3, 40.0 }, { 3, 3, 30.0 }, { 5, 5, 50.0 }, { 9, 7, 45.0 }, { 127, 47, 100.0 } };

constexpr int kOsBlock = 64;

std::vector<float> upsampleAll (Oversampler4x& os, const std::vector<float>& in, int block = kOsBlock)
{
    const int n = static_cast<int> (in.size());
    std::vector<float> out (static_cast<size_t> (4 * n));
    for (int pos = 0; pos < n; pos += block)
        os.upsample (in.data() + pos, out.data() + 4 * pos, std::min (block, n - pos));
    return out;
}

std::vector<float> downsampleAll (Oversampler4x& os, const std::vector<float>& in4x, int block = kOsBlock)
{
    const int n = static_cast<int> (in4x.size()) / 4;
    std::vector<float> out (static_cast<size_t> (n));
    for (int pos = 0; pos < n; pos += block)
        os.downsample (in4x.data() + 4 * pos, out.data() + pos, std::min (block, n - pos));
    return out;
}

std::vector<float> roundTrip (Oversampler4x& os, const std::vector<float>& in, int block = kOsBlock)
{
    return downsampleAll (os, upsampleAll (os, in, block), block);
}

Oversampler4x makeOversampler (const OsConfig& c, int maxBlock = kOsBlock)
{
    Oversampler4x os;
    os.prepare (c.taps1, c.taps2, c.attenDb, maxBlock);
    return os;
}

//==============================================================================
// Oversampler4x
//==============================================================================

void testOversamplerMatchesDirectForm()
{
    double worstUp = 0.0, worstDown = 0.0;
    for (const auto& c : kOsConfigs)
    {
        const RefOversampler ref (c);
        auto os = makeOversampler (c);

        CHECK_MSG (os.latency() == ref.latency, "taps %d/%d: latency %d, expected %d", c.taps1, c.taps2, os.latency(), ref.latency);
        CHECK ((2 * ref.upDelay4x + ref.pad4x) % 4 == 0);

        const auto x = testutil::noise (700, static_cast<uint32_t> (c.taps1 * 100 + c.taps2));
        const double upErr = maxDiff (upsampleAll (os, x), ref.up (toDouble (x)));
        CHECK_MSG (upErr < 1e-5, "taps %d/%d: upsample differs from the direct form by %.3g", c.taps1, c.taps2, upErr);

        const auto v = testutil::noise (2800, static_cast<uint32_t> (c.taps1 * 100 + c.taps2 + 1));
        const double downErr = maxDiff (downsampleAll (os, v), ref.down (toDouble (v)));
        CHECK_MSG (downErr < 1e-5, "taps %d/%d: downsample differs from the direct form by %.3g", c.taps1, c.taps2, downErr);

        worstUp = std::max (worstUp, upErr);
        worstDown = std::max (worstDown, downErr);
    }
    CHECK (makeOversampler (kDefaultOs).latency() == 37);   // 31 + (11 + 1) / 2
    std::printf ("  Oversampler4x against direct-form filtering: up %.2e, down %.2e (limit 1e-5)\n", worstUp, worstDown);
}

void testOversamplerImpulseAndLatency()
{
    for (const auto& c : kOsConfigs)
    {
        const RefOversampler ref (c);
        auto os = makeOversampler (c);
        const int latency = os.latency();
        const int length = 2 * latency + 24;

        std::vector<float> impulse (static_cast<size_t> (length), 0.0f);
        impulse[0] = 1.0f;
        const auto g = roundTrip (os, impulse);

        // The response peaks at latency() and is symmetric about it: a linear-phase filter
        // with a delay of exactly latency() samples.
        int peak = 0;
        double sum = 0.0, maxAsym = 0.0, maxTail = 0.0;
        for (int i = 0; i < length; ++i)
        {
            if (std::abs (g[static_cast<size_t> (i)]) > std::abs (g[static_cast<size_t> (peak)])) peak = i;
            sum += static_cast<double> (g[static_cast<size_t> (i)]);
            if (i > 2 * latency) maxTail = std::max (maxTail, static_cast<double> (std::abs (g[static_cast<size_t> (i)])));
        }
        for (int i = 1; i <= latency; ++i)
            maxAsym = std::max (maxAsym, std::abs (static_cast<double> (g[static_cast<size_t> (latency + i)]) - static_cast<double> (g[static_cast<size_t> (latency - i)])));
        CHECK_MSG (peak == latency, "taps %d/%d: impulse peak at %d, latency() says %d", c.taps1, c.taps2, peak, latency);
        CHECK_MSG (maxAsym < 1e-6, "taps %d/%d: impulse response asymmetric by %.3g", c.taps1, c.taps2, maxAsym);
        CHECK (maxTail == 0.0);                 // nothing after the filters have run out
        CHECK_NEAR (sum, 1.0, 1e-5);            // unity gain at DC

        const auto refG = ref.down (ref.up (toDouble (impulse)));
        CHECK (maxDiff (g, refG) < 1e-6);

        // An impulse somewhere else gives the same response, moved: the round trip is time invariant.
        os.reset();
        std::vector<float> late (static_cast<size_t> (length + 9), 0.0f);
        late[9] = 1.0f;
        const auto gLate = roundTrip (os, late);
        bool same = true;
        for (int i = 0; i < length; ++i)
            same = same && gLate[static_cast<size_t> (i + 9)] == g[static_cast<size_t> (i)];
        CHECK (same);
    }
}

void testOversamplerKeepsOriginalSamples()
{
    // The centre tap of an interpolating half-band stage is exactly 1, so the input samples
    // appear untouched in the 4x signal, three new samples between each two.
    for (const auto& c : kOsConfigs)
    {
        const RefOversampler ref (c);
        auto os = makeOversampler (c);
        const auto x = testutil::noise (500, 31);
        const auto up = upsampleAll (os, x);
        bool exact = true;
        for (int m = 0; 4 * m + ref.upDelay4x < static_cast<int> (up.size()); ++m)
            exact = exact && up[static_cast<size_t> (4 * m + ref.upDelay4x)] == x[static_cast<size_t> (m)];
        CHECK_MSG (exact, "taps %d/%d: input samples not preserved at 4x", c.taps1, c.taps2);
    }
}

void testOversamplerSineRoundTrip()
{
    const double fs = 48000.0;
    const double amp = 0.5;
    auto os = makeOversampler (kDefaultOs, 256);
    const int latency = os.latency();

    for (double hz : { 100.0, 1000.0, 10000.0 })
    {
        os.reset();
        const int first = 1000, count = 48000;
        const auto in = testutil::sine (first + count, hz, fs, static_cast<float> (amp));
        const auto out = roundTrip (os, in, 256);

        const double omega = kTwoPi * hz / fs;
        const SineFit fitIn = fitSine (in, first, count, omega), fitOut = fitSine (out, first, count, omega);
        const double gainDb = testutil::toDb (fitOut.amplitude / fitIn.amplitude);
        // A pure delay of `latency` samples turns the phase by -omega * latency and nothing else.
        const double phaseError = wrapPhase (fitOut.phase - fitIn.phase + omega * latency);
        double residual = 0.0;
        for (int i = first; i < first + count; ++i)
            residual = std::max (residual, std::abs (static_cast<double> (out[static_cast<size_t> (i)]) - static_cast<double> (in[static_cast<size_t> (i - latency)])));

        CHECK_MSG (std::abs (gainDb) <= 0.05, "%.0f Hz: round-trip gain %.4f dB", hz, gainDb);
        CHECK_MSG (std::abs (phaseError) <= 1e-4, "%.0f Hz: phase error %.3g rad beyond the delay", hz, phaseError);
        // Sample by sample against the delayed input: 60 dB down, which a quarter-sample
        // timing error at 10 kHz would already miss by a wide margin.
        CHECK_MSG (residual <= amp * dbToGain (-60.0), "%.0f Hz: residual %.1f dB", hz, testutil::toDb (residual / amp));
        std::printf ("  Oversampler4x round trip %5.0f Hz: gain %+.5f dB, phase error %+.1e rad, residual %.1f dB\n",
                     hz, gainDb, phaseError, testutil::toDb (residual / amp));
    }
}

/** Largest amplitude among the images of a sine of `hz` in the upsampled signal, relative to the sine. */
double worstImage (Oversampler4x& os, double hz, double fs, double* fundamentalGainDb)
{
    // 0.1 s at the 4x rate holds a whole number of cycles of every multiple of 10 Hz, so the
    // sine and its images are orthogonal over the window and can be measured separately.
    const double fs4 = 4.0 * fs;
    const int settle = 600, count4x = static_cast<int> (std::lround (0.1 * fs4));
    const double amp = 0.5;
    os.reset();
    const auto in = testutil::sine (settle + count4x / 4, hz, fs, static_cast<float> (amp));
    const auto up = upsampleAll (os, in);

    const double fundamental = fitSine (up, 4 * settle, count4x, kTwoPi * hz / fs4).amplitude;
    if (fundamentalGainDb != nullptr)
        *fundamentalGainDb = testutil::toDb (fundamental / amp);

    double worst = 0.0;
    for (double image : { fs - hz, fs + hz, 2.0 * fs - hz })
        worst = std::max (worst, fitSine (up, 4 * settle, count4x, kTwoPi * image / fs4).amplitude);
    return worst / fundamental;
}

void testOversamplerImageRejection()
{
    const double fs = 48000.0;
    auto os = makeOversampler (kDefaultOs);
    const double limitDb = -(kDefaultOs.attenDb - 10.0);
    double worstDb = -1e9;
    for (double hz : { 100.0, 1000.0, 10000.0, 18000.0, 20000.0 })
    {
        double levelDb = 0.0;
        const double imageDb = testutil::toDb (worstImage (os, hz, fs, &levelDb));
        CHECK_MSG (imageDb <= limitDb, "%.0f Hz: strongest image at %.1f dB, limit %.1f dB", hz, imageDb, limitDb);
        CHECK_MSG (std::abs (levelDb) <= 0.01, "%.0f Hz: level changed by %.4f dB at 4x", hz, levelDb);
        worstDb = std::max (worstDb, imageDb);
    }
    std::printf ("  Oversampler4x images of 100 Hz .. 20 kHz at 48 kHz: strongest %.1f dB (limit %.1f dB)\n", worstDb, limitDb);
}

void testOversamplerUpFilterResponse()
{
    // The whole interpolation filter, measured as the 4x impulse response of upsample().
    // Kaiser's relation gives the transition band of the outer stage for its length; below
    // it the response must be flat, above it (all the way to the 4x Nyquist) everything must
    // be at least attenuationDb - 10 dB down.
    for (const OsConfig& c : { kDefaultOs, OsConfig { 47, 17, 60.0 }, OsConfig { 31, 11, 40.0 } })
    {
        auto os = makeOversampler (c);
        std::vector<float> impulse (static_cast<size_t> (c.taps1 + c.taps2), 0.0f);
        impulse[0] = 1.0f;
        const auto u = toDouble (upsampleAll (os, impulse));

        const double width2x = (c.attenDb - 7.95) / (2.285 * (c.taps1 - 1));    // radians per 2x-rate sample
        const double passEdge = 0.5 * (0.5 * kPiRef - 0.5 * width2x);           // radians per 4x-rate sample
        const double stopEdge = 0.5 * (0.5 * kPiRef + 0.5 * width2x);

        double passError = 0.0, stopPeak = 0.0;
        const int grid = 1200;
        for (int i = 0; i <= grid; ++i)
        {
            passError = std::max (passError, std::abs (std::abs (dtft (u, passEdge * i / grid)) / 4.0 - 1.0));
            stopPeak = std::max (stopPeak, std::abs (dtft (u, stopEdge + (kPiRef - stopEdge) * i / grid)) / 4.0);
        }
        // A half-band filter's passband error mirrors its stopband leakage, so the same limit
        // applies to both, once per stage in the passband.
        const double limit = dbToGain (-(c.attenDb - 10.0));
        CHECK_MSG (passError <= 2.0 * limit, "taps %d/%d: passband off by %.2e, limit %.2e", c.taps1, c.taps2, passError, 2.0 * limit);
        CHECK_MSG (stopPeak <= limit, "taps %d/%d: stopband at %.1f dB, limit %.1f dB",
                   c.taps1, c.taps2, testutil::toDb (stopPeak), -(c.attenDb - 10.0));
        std::printf ("  Oversampler4x %d/%d taps, %.0f dB design: passband within %.5f dB, stopband %.1f dB\n",
                     c.taps1, c.taps2, c.attenDb, testutil::toDb (1.0 + passError), testutil::toDb (stopPeak));

        // Gain 4 in total (2 per stage), shared equally by the four output phases, so that a
        // constant input gives a constant output: no ripple at the new sample rate.
        for (int phase = 0; phase < 4; ++phase)
        {
            double phaseSum = 0.0;
            for (size_t i = static_cast<size_t> (phase); i < u.size(); i += 4) phaseSum += u[i];
            CHECK_NEAR (phaseSum, 1.0, 2e-6);
        }
    }
}

void testOversamplerDownRejection()
{
    // downsample() on its own. Tones in the base band come through at unity gain; tones above
    // the transition band, which would fold back into the base band, are rejected.
    const double fs4 = 192000.0, fs = 48000.0, amp = 0.5;
    auto os = makeOversampler (kDefaultOs);
    const int settle = 400, count = 4800;

    for (double hz : { 100.0, 1000.0, 10000.0, 18000.0 })
    {
        os.reset();
        const auto in4 = testutil::sine (4 * (settle + count), hz, fs4, static_cast<float> (amp));
        const auto out = downsampleAll (os, in4);
        const double gainDb = testutil::toDb (fitSine (out, settle, count, kTwoPi * hz / fs).amplitude / amp);
        CHECK_MSG (std::abs (gainDb) <= 0.01, "%.0f Hz through downsample(): %.4f dB", hz, gainDb);
    }

    const double limit = amp * dbToGain (-(kDefaultOs.attenDb - 10.0));
    double worst = 0.0;
    for (double hz : { 28000.0, 36000.0, 47900.0, 48000.0, 48100.0, 60000.0, 71000.0, 80000.0, 95000.0, 96000.0 })
    {
        os.reset();
        // Phase offset so that the tones at exactly fs and 2 fs are not sampled at their zero crossings.
        const auto in4 = testutil::sine (4 * (settle + count), hz, fs4, static_cast<float> (amp), 0.7);
        const auto out = downsampleAll (os, in4);
        double peak = 0.0;
        for (int i = settle; i < settle + count; ++i)
            peak = std::max (peak, static_cast<double> (std::abs (out[static_cast<size_t> (i)])));
        CHECK_MSG (peak <= limit, "%.0f Hz at 4x leaks through downsample() at %.1f dB", hz, testutil::toDb (peak / amp));
        worst = std::max (worst, peak / amp);
    }
    std::printf ("  Oversampler4x downsample: out-of-band tones at most %.1f dB (limit %.1f dB)\n",
                 testutil::toDb (worst), -(kDefaultOs.attenDb - 10.0));
}

void testOversamplerDcLevel()
{
    for (const auto& c : kOsConfigs)
    {
        auto os = makeOversampler (c);
        const int n = 2 * (c.taps1 + c.taps2) + 64;
        const std::vector<float> dc (static_cast<size_t> (n), 1.0f);
        const auto up = upsampleAll (os, dc);
        const auto back = downsampleAll (os, up);
        double upErr = 0.0, backErr = 0.0;
        for (int i = n - 32; i < n; ++i)
        {
            for (int p = 0; p < 4; ++p)
                upErr = std::max (upErr, std::abs (static_cast<double> (up[static_cast<size_t> (4 * i + p)]) - 1.0));
            backErr = std::max (backErr, std::abs (static_cast<double> (back[static_cast<size_t> (i)]) - 1.0));
        }
        CHECK_MSG (upErr < 2e-6, "taps %d/%d: DC at 4x off by %.3g", c.taps1, c.taps2, upErr);
        CHECK_MSG (backErr < 2e-6, "taps %d/%d: DC after the round trip off by %.3g", c.taps1, c.taps2, backErr);
    }
}

void testOversamplerRoundTripMagnitude()
{
    // Three independent views of the same number: the helper, the frequency response of the
    // direct-form reference's impulse response, and a sine actually sent through the code.
    for (const OsConfig& c : { kDefaultOs, OsConfig { 65, 21, 80.0 }, OsConfig { 31, 11, 60.0 }, OsConfig { 9, 7, 45.0 } })
    {
        const RefOversampler ref (c);
        auto os = makeOversampler (c);
        const int latency = os.latency();

        std::vector<double> impulse (static_cast<size_t> (2 * latency + 8), 0.0);
        impulse[0] = 1.0;
        const auto refG = ref.down (ref.up (impulse));

        double worstRef = 0.0, worstMeasured = 0.0;
        for (double fs : kSampleRates)
        {
            for (double ratio : { 0.001, 0.02, 0.2, 0.35, 0.42, 0.45, 0.48, 0.495 })
            {
                const double hz = ratio * fs, omega = kTwoPi * ratio;
                const double helper = os.roundTripMagnitude (hz, fs);

                const double expected = std::abs (dtft (refG, omega));
                CHECK_MSG (std::abs (helper - expected) <= 1e-6, "taps %d/%d, %.0f Hz at %.0f: helper %.8f, reference %.8f",
                           c.taps1, c.taps2, hz, fs, helper, expected);
                worstRef = std::max (worstRef, std::abs (helper - expected));

                os.reset();
                const int first = 2 * latency + 64, count = 6000;
                const auto in = testutil::sine (first + count, hz, fs, 0.5f);
                const auto out = roundTrip (os, in);
                const double measured = fitSine (out, first, count, omega).amplitude / fitSine (in, first, count, omega).amplitude;
                CHECK_MSG (std::abs (helper - measured) <= 2e-5, "taps %d/%d, %.0f Hz at %.0f: helper %.7f, measured %.7f",
                           c.taps1, c.taps2, hz, fs, helper, measured);
                worstMeasured = std::max (worstMeasured, std::abs (helper - measured));
            }

            // DC passes unchanged, and a sampled signal cannot tell f from fs - f.
            CHECK_NEAR (os.roundTripMagnitude (0.0, fs), 1.0, 1e-6);
            CHECK_NEAR (os.roundTripMagnitude (0.3 * fs, fs), os.roundTripMagnitude (0.7 * fs, fs), 1e-9);
        }
        CHECK (os.roundTripMagnitude (1000.0, 0.0) == 0.0);
        std::printf ("  Oversampler4x %d/%d roundTripMagnitude: off the reference by %.1e, off a measured sine by %.1e\n",
                     c.taps1, c.taps2, worstRef, worstMeasured);
    }

    // Closed forms for the default filters. In the audio band the round trip is within
    // 0.05 dB of unity. At the base Nyquist frequency each pass through the outer half-band
    // filter is at exactly half amplitude, the inner filter is still flat there, and the two
    // halves of the spectrum that meet at Nyquist add: 2 * (1/2)^2 = 1/2.
    auto os = makeOversampler (kDefaultOs);
    for (double hz : { 100.0, 1000.0, 10000.0 })
        CHECK (std::abs (testutil::toDb (os.roundTripMagnitude (hz, 48000.0))) <= 0.05);
    for (double fs : kSampleRates)
        CHECK_NEAR (os.roundTripMagnitude (0.5 * fs, fs), 0.5, 1e-3);
}

void testOversamplerBlockInvariance()
{
    for (const OsConfig& c : { kDefaultOs, OsConfig { 65, 21, 80.0 }, OsConfig { 7, 3, 40.0 } })
    {
        const int total = 5000, maxBlock = 256;
        const auto x = testutil::noise (total, 404);
        const auto x4 = testutil::noise (4 * total, 405);

        // One call for everything (larger than maxBlockSize, so it is cut up inside).
        auto whole = makeOversampler (c, maxBlock);
        std::vector<float> upWhole (static_cast<size_t> (4 * total)), downWhole (static_cast<size_t> (total));
        whole.upsample (x.data(), upWhole.data(), total);
        whole.downsample (x4.data(), downWhole.data(), total);

        for (uint32_t seed : { 1u, 2u, 3u })
        {
            auto os = makeOversampler (c, maxBlock);
            std::vector<float> up (static_cast<size_t> (4 * total)), down (static_cast<size_t> (total));
            // Upsample and downsample calls interleaved, as a clipper makes them.
            testutil::forRandomBlocks (total, maxBlock, seed, [&] (int offset, int n)
            {
                os.upsample (x.data() + offset, up.data() + 4 * offset, n);
                os.downsample (x4.data() + 4 * offset, down.data() + offset, n);
            });
            CHECK_MSG (testutil::identical (up, upWhole), "taps %d/%d seed %u: upsample depends on the block size", c.taps1, c.taps2, seed);
            CHECK_MSG (testutil::identical (down, downWhole), "taps %d/%d seed %u: downsample depends on the block size", c.taps1, c.taps2, seed);
        }

        // One sample at a time, with empty calls in between.
        auto single = makeOversampler (c, 1);
        std::vector<float> up (static_cast<size_t> (4 * total)), down (static_cast<size_t> (total));
        for (int i = 0; i < total; ++i)
        {
            single.upsample (x.data() + i, up.data() + 4 * i, 1);
            single.upsample (x.data() + i, up.data() + 4 * i, 0);
            single.downsample (x4.data() + 4 * i, down.data() + i, 1);
            single.downsample (x4.data() + 4 * i, down.data() + i, 0);
        }
        CHECK (testutil::identical (up, upWhole));
        CHECK (testutil::identical (down, downWhole));

        // The block size given to prepare() only sizes buffers: it must not show in the output,
        // whether the calls are smaller than it, equal to it or larger.
        for (int prepared : { 3, 17, 100, 4096 })
        {
            for (int call : { 1, prepared, 2 * prepared + 1 })
            {
                auto os = makeOversampler (c, prepared);
                std::vector<float> upOther (static_cast<size_t> (4 * total)), downOther (static_cast<size_t> (total));
                for (int pos = 0; pos < total; pos += call)
                {
                    const int n = std::min (call, total - pos);
                    os.upsample (x.data() + pos, upOther.data() + 4 * pos, n);
                    os.downsample (x4.data() + 4 * pos, downOther.data() + pos, n);
                }
                CHECK_MSG (testutil::identical (upOther, upWhole) && testutil::identical (downOther, downWhole),
                           "taps %d/%d: output depends on maxBlockSize %d (calls of %d)", c.taps1, c.taps2, prepared, call);
            }
        }
    }
}

void testOversamplerNoAllocation()
{
    const int maxBlock = 512;
    auto os = makeOversampler (kDefaultOs, maxBlock);
    const auto x = testutil::noise (3 * maxBlock, 9);
    std::vector<float> up (static_cast<size_t> (12 * maxBlock)), down (static_cast<size_t> (3 * maxBlock));

    testutil::AllocGuard guard;
    for (int n : { 1, 7, 64, maxBlock, 3 * maxBlock, 0 })
    {
        os.upsample (x.data(), up.data(), n);
        os.downsample (up.data(), down.data(), n);
    }
    const int latency = os.latency();
    const double magnitude = os.roundTripMagnitude (1000.0, 48000.0);
    os.reset();
    CHECK (guard.count() == 0);
    CHECK (latency == 37 && magnitude > 0.99);
}

void testOversamplerSilenceAndExtremes()
{
    for (const OsConfig& c : { kDefaultOs, OsConfig { 65, 21, 80.0 } })
    {
        auto os = makeOversampler (c);
        const int n = 600;

        // Silence in, exact silence out.
        {
            const std::vector<float> zeros (static_cast<size_t> (n), 0.0f);
            CHECK (testutil::maxAbs (upsampleAll (os, zeros)) == 0.0);
            CHECK (testutil::maxAbs (downsampleAll (os, std::vector<float> (static_cast<size_t> (4 * n), 0.0f))) == 0.0);
        }

        // Loud noise, then silence: once the filters have run out (their combined length, in
        // base-rate samples, is well under taps1 + taps2) the output is exactly zero again.
        {
            auto x = testutil::noise (n, 17, 1.0e6f);
            auto x4 = testutil::noise (4 * n, 18, 1.0e6f);
            const int stop = 300, clear = stop + c.taps1 + c.taps2;
            std::fill (x.begin() + stop, x.end(), 0.0f);
            std::fill (x4.begin() + 4 * stop, x4.end(), 0.0f);
            const auto up = upsampleAll (os, x);
            const auto down = downsampleAll (os, x4);

            bool finite = true;
            for (float v : up) finite = finite && std::isfinite (v);
            for (float v : down) finite = finite && std::isfinite (v);
            CHECK (finite);
            // The filters are close to unity gain: the level stays in the same order of magnitude.
            CHECK (testutil::maxAbs (up) > 1.0e5 && testutil::maxAbs (up) < 1.0e7);
            CHECK (testutil::maxAbs (down) > 1.0e4 && testutil::maxAbs (down) < 1.0e7);

            double upTail = 0.0, downTail = 0.0;
            for (int i = clear; i < n; ++i)
            {
                for (int p = 0; p < 4; ++p)
                    upTail = std::max (upTail, static_cast<double> (std::abs (up[static_cast<size_t> (4 * i + p)])));
                downTail = std::max (downTail, static_cast<double> (std::abs (down[static_cast<size_t> (i)])));
            }
            CHECK (upTail == 0.0);
            CHECK (downTail == 0.0);
        }

        // Full-scale 1e6 square wave at the worst frequency for the filters, and denormal input.
        {
            os.reset();
            std::vector<float> square (static_cast<size_t> (n));
            for (int i = 0; i < n; ++i) square[static_cast<size_t> (i)] = ((i / 3) % 2 == 0) ? 1.0e6f : -1.0e6f;
            const auto out = roundTrip (os, square);
            bool finite = true;
            for (float v : out) finite = finite && std::isfinite (v);
            CHECK (finite);

            os.reset();
            const auto tiny = roundTrip (os, std::vector<float> (static_cast<size_t> (n), 1.0e-39f));
            finite = true;
            for (float v : tiny) finite = finite && std::isfinite (v) && std::abs (v) < 1.0e-37f;
            CHECK (finite);
        }
    }
}

void testOversamplerResetAndPrepare()
{
    const auto x = testutil::noise (800, 60);
    const auto dirt = testutil::noise (333, 61, 3.0f);

    auto fresh = makeOversampler (kDefaultOs);
    const auto wantUp = upsampleAll (fresh, x);
    const auto wantDown = downsampleAll (fresh, wantUp);

    // reset() forgets everything.
    {
        auto os = makeOversampler (kDefaultOs);
        (void) roundTrip (os, dirt);
        os.reset();
        const auto up = upsampleAll (os, x);
        CHECK (testutil::identical (up, wantUp));
        CHECK (testutil::identical (downsampleAll (os, up), wantDown));
    }

    // prepare() with other settings and back again gives the original behaviour, cleared.
    {
        auto os = makeOversampler (kDefaultOs);
        (void) roundTrip (os, dirt);
        os.prepare (9, 7, 45.0, 16);
        CHECK (os.latency() == 4 + (3 + 1) / 2);
        (void) roundTrip (os, dirt, 16);
        os.prepare (kDefaultOs.taps1, kDefaultOs.taps2, kDefaultOs.attenDb, kOsBlock);
        CHECK (os.latency() == 37);
        const auto up = upsampleAll (os, x);
        CHECK (testutil::identical (up, wantUp));
        CHECK (testutil::identical (downsampleAll (os, up), wantDown));
    }

    // A copy carries the filter state with it and then runs on its own.
    {
        auto a = makeOversampler (kDefaultOs);
        const std::vector<float> head (x.begin(), x.begin() + 400), tail (x.begin() + 400, x.end());
        const auto upHead = upsampleAll (a, head);
        (void) downsampleAll (a, upHead);
        Oversampler4x b = a;
        const auto upA = upsampleAll (a, tail);
        (void) upsampleAll (a, dirt);      // must not disturb the copy
        const auto upB = upsampleAll (b, tail);
        CHECK (testutil::identical (upA, upB));
        CHECK (testutil::identical (upA, std::vector<float> (wantUp.begin() + 1600, wantUp.end())));
        CHECK (testutil::identical (downsampleAll (b, upB), std::vector<float> (wantDown.begin() + 400, wantDown.end())));
    }

    // Even or too-short lengths are raised to the next valid odd length.
    {
        Oversampler4x os;
        os.prepare (62, 22, 80.0, kOsBlock);
        CHECK (os.latency() == 37);
        CHECK (testutil::identical (upsampleAll (os, x), wantUp));

        os.prepare (1, 0, 80.0, 0);     // becomes 3 / 3 taps, block size 1
        CHECK (os.latency() == 1 + (1 + 1) / 2);
        const RefOversampler ref (OsConfig { 3, 3, 80.0 });
        CHECK (maxDiff (upsampleAll (os, x), ref.up (toDouble (x))) < 1e-5);
    }

    // Used before prepare(): defined, silent output.
    {
        Oversampler4x os;
        CHECK (os.latency() == 0);
        std::vector<float> up (16, 9.0f), down (4, 9.0f);
        os.upsample (x.data(), up.data(), 4);
        os.downsample (up.data(), down.data(), 4);
        os.reset();
        CHECK (testutil::maxAbs (up) == 0.0 && testutil::maxAbs (down) == 0.0);
    }
}

void reportOversamplerSpeed()
{
    using Clock = std::chrono::steady_clock;
    const int block = 512;
    auto os = makeOversampler (kDefaultOs, block);
    const auto x = testutil::noise (block, 3);
    std::vector<float> up (static_cast<size_t> (4 * block)), down (static_cast<size_t> (block));

    const int batches = kTimingIsMeaningful ? 300 : 2;
    double best = 1e30;
    float sink = 0.0f;
    for (int b = 0; b < batches; ++b)
    {
        const auto t0 = Clock::now();
        os.upsample (x.data(), up.data(), block);
        os.downsample (up.data(), down.data(), block);
        const auto t1 = Clock::now();
        sink += down[static_cast<size_t> (b % block)];
        best = std::min (best, std::chrono::duration<double, std::nano> (t1 - t0).count() / block);
    }
    CHECK (std::isfinite (sink));
    std::printf ("  Oversampler4x 63/23 taps: %.1f ns per base-rate sample for up + down%s\n", best,
                 kTimingIsMeaningful ? "" : "  (unoptimised or sanitizer build, not a measurement)");
}

} // namespace

int main()
{
    testFftAgainstDirectDft();
    testFftLargeSizes();
    testFftKnownSignals();
    testFftInverse();
    testFftBuffersAndState();
    testFftSizeHandling();
    testFftNoAllocation();
    reportFftSpeed();

    testBesselI0();
    testKaiserFormulas();
    testKaiserDesignsMeetTheirSpec();
    testKaiserWindow();
    testHannWindow();
    testLowpassDesign();

    testOversamplerMatchesDirectForm();
    testOversamplerImpulseAndLatency();
    testOversamplerKeepsOriginalSamples();
    testOversamplerSineRoundTrip();
    testOversamplerImageRejection();
    testOversamplerUpFilterResponse();
    testOversamplerDownRejection();
    testOversamplerDcLevel();
    testOversamplerRoundTripMagnitude();
    testOversamplerBlockInvariance();
    testOversamplerNoAllocation();
    testOversamplerSilenceAndExtremes();
    testOversamplerResetAndPrepare();
    reportOversamplerSpeed();

    return testutil::finish ("test_util_freq");
}
