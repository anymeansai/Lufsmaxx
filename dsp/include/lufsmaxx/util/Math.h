#pragma once

#include <algorithm>
#include <cmath>

namespace lufsmaxx {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr double kPiD = 3.14159265358979323846;

/** dB -> linear amplitude. */
inline float dbToLin (float db) noexcept { return std::exp (0.11512925464970229f * db); }

/** Linear amplitude -> dB. Values at or below 1e-20 give -400 dB. */
inline float linToDb (float lin) noexcept { return lin > 1e-20f ? 8.685889638065035f * std::log (lin) : -400.0f; }

/** Coefficient a of y += a * (x - y) for a one-pole smoother with time constant tau seconds. tau <= 0 gives 1 (no smoothing). */
inline float onePoleCoeff (double tauSeconds, double sampleRate) noexcept
{
    return tauSeconds > 0.0 ? static_cast<float> (1.0 - std::exp (-1.0 / (tauSeconds * sampleRate))) : 1.0f;
}

inline int roundToInt (double v) noexcept { return static_cast<int> (std::lround (v)); }

/** Smallest power of two >= v (v >= 1). */
inline int nextPow2 (int v) noexcept { int p = 1; while (p < v) p <<= 1; return p; }

/** Multiple of the 44.1/48 kHz family the rate belongs to: 1 for <= 50 kHz, 2 for <= 100 kHz, 4 above. */
inline int rateFactor (double sampleRate) noexcept { return sampleRate <= 50000.0 ? 1 : (sampleRate <= 100000.0 ? 2 : 4); }

} // namespace lufsmaxx
