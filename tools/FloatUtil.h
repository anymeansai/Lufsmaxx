#pragma once
// Small numeric helpers shared by the offline tools.

#include <cmath>
#include <limits>

namespace lufsmaxx::tools {

/** double -> float, rounding to nearest. Magnitudes that round past the float range give
    +-infinity (a plain cast is not defined for them); NaN stays NaN. */
inline float narrowToFloat (double v) noexcept
{
    static_assert (std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559,
                   "the tools assume IEEE 754 float and double");
    constexpr double roundsToInfinity = 0x1.ffffffp127;    // halfway between FLT_MAX and 2^128
    if (v >= roundsToInfinity)  return std::numeric_limits<float>::infinity();
    if (v <= -roundsToInfinity) return -std::numeric_limits<float>::infinity();
    return static_cast<float> (v);
}

/** Level of silence in the facts the tools print: a finite stand-in for minus infinity. */
inline constexpr double kSilenceDb = -400.0;

/** Linear amplitude -> dB, never below kSilenceDb. */
inline double linearToDb (double linear) noexcept
{
    if (! (linear > 0.0))
        return kSilenceDb;
    const double db = 20.0 * std::log10 (linear);
    return db > kSilenceDb ? db : kSilenceDb;
}

} // namespace lufsmaxx::tools
