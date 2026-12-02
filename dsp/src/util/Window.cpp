#include "lufsmaxx/util/Window.h"

#include <algorithm>
#include <cmath>

#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

namespace {

// Constants of Kaiser's empirical window formulas (J. F. Kaiser, "Nonrecursive digital filter
// design using the I0-sinh window function", 1974). They are published fits, not tuning.
constexpr double kKaiserHighAttenDb = 50.0;     // above: beta is linear in the attenuation
constexpr double kKaiserLowAttenDb = 21.0;      // below: beta = 0 (rectangular window)
constexpr double kKaiserHighSlope = 0.1102;
constexpr double kKaiserHighOffsetDb = 8.7;
constexpr double kKaiserMidPowerGain = 0.5842;
constexpr double kKaiserMidPower = 0.4;
constexpr double kKaiserMidSlope = 0.07886;
constexpr double kKaiserLengthOffsetDb = 7.95;
constexpr double kKaiserLengthSlope = 14.36;    // per transition width in cycles per sample

// The series is cut off when a term no longer changes the sum. The term limit only matters
// for arguments far outside the useful range (and for NaN), where it keeps the loop finite.
constexpr double kSeriesRelativeTolerance = 1.0e-17;
constexpr int kSeriesMaxTerms = 2000;

/** Kaiser window value at position r in -1 .. 1 (0 = centre), before division by I0 (beta). */
double kaiserNumerator (double r, double beta)
{
    return besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r)));
}

/** Position of tap n of `length` on the -1 .. 1 axis. Exactly antisymmetric about the centre,
    which is what makes the windows exactly symmetric. */
double windowPosition (int n, int length)
{
    return length > 1 ? static_cast<double> (2 * n - (length - 1)) / static_cast<double> (length - 1) : 0.0;
}

} // namespace

double besselI0 (double x)
{
    // I0 (x) = sum_k ((x/2)^k / k!)^2. Every term is positive, so nothing cancels and the
    // sum keeps full double precision.
    const double quarterSquare = 0.25 * x * x;
    double term = 1.0;
    double sum = 1.0;
    for (int k = 1; k < kSeriesMaxTerms; ++k)
    {
        term *= quarterSquare / (static_cast<double> (k) * static_cast<double> (k));
        sum += term;
        if (term < sum * kSeriesRelativeTolerance)
            break;
    }
    return sum;
}

double kaiserBetaForAttenuation (double attenuationDb)
{
    if (attenuationDb > kKaiserHighAttenDb)
        return kKaiserHighSlope * (attenuationDb - kKaiserHighOffsetDb);

    if (attenuationDb >= kKaiserLowAttenDb)
    {
        const double over = attenuationDb - kKaiserLowAttenDb;
        return kKaiserMidPowerGain * std::pow (over, kKaiserMidPower) + kKaiserMidSlope * over;
    }

    return 0.0;
}

int kaiserLengthEstimate (double attenuationDb, double transitionWidthRadians)
{
    if (! (transitionWidthRadians > 0.0))
        return 1;

    const double widthCycles = transitionWidthRadians / (2.0 * kPiD);
    const double taps = (attenuationDb - kKaiserLengthOffsetDb) / (kKaiserLengthSlope * widthCycles) + 1.0;
    return taps > 1.0 ? static_cast<int> (std::ceil (taps)) : 1;
}

void kaiserWindow (float* w, int length, double beta)
{
    // Divided, not multiplied by a reciprocal: the centre is then I0 (beta) / I0 (beta), exactly 1.
    const double peak = besselI0 (beta);
    for (int n = 0; n < length; ++n)
        w[n] = static_cast<float> (kaiserNumerator (windowPosition (n, length), beta) / peak);
}

void hannWindowPeriodic (float* w, int length)
{
    for (int n = 0; n < length; ++n)
        w[n] = static_cast<float> (0.5 - 0.5 * std::cos (2.0 * kPiD * n / length));
}

void designLowpassKaiser (float* h, int taps, double cutoffNormalised, double beta, double gain)
{
    if (taps <= 0)
        return;

    const double cutoff = std::clamp (cutoffNormalised, 0.0, 0.5);
    const double centre = 0.5 * (taps - 1);

    // Ideal low-pass impulse response times the window, in double; evaluated twice (once to
    // find the sum, once to write the scaled taps) so that no scratch buffer is needed.
    const auto tap = [=] (int n)
    {
        const double t = n - centre;
        const double ideal = (t == 0.0) ? 2.0 * cutoff
                                        : std::sin (2.0 * kPiD * cutoff * t) / (kPiD * t);
        return ideal * kaiserNumerator (windowPosition (n, taps), beta);
    };

    double sum = 0.0;
    for (int n = 0; n < taps; ++n)
        sum += tap (n);

    // A cutoff of 0 has no pass band to normalise; it gives silence instead of a division by 0.
    const double scale = (sum != 0.0) ? gain / sum : 0.0;
    for (int n = 0; n < taps; ++n)
        h[n] = static_cast<float> (tap (n) * scale);
}

} // namespace lufsmaxx
