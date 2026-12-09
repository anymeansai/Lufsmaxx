#pragma once
// Small numeric helpers shared by the offline tools.

#include <cmath>
#include <cstdint>
#include <limits>

#if defined (__SSE2__) || defined (_M_X64) || defined (_M_AMD64) || (defined (_M_IX86_FP) && _M_IX86_FP >= 2)
 #include <xmmintrin.h>
 #define LUFSMAXX_TOOLS_FLUSH_MXCSR 1
#elif defined (__aarch64__) && (defined (__GNUC__) || defined (__clang__))
 #define LUFSMAXX_TOOLS_FLUSH_FPCR 1
#endif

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

/** While in scope, the calling thread treats denormal numbers as zero (flush-to-zero and
    denormals-are-zero), the mode a plug-in host wrapper sets around process(). The offline render
    runs the engine in this mode so that it computes what the plug-in computes. The previous mode
    comes back at the end of the scope. On a processor this file does not know it does nothing
    (see `supported`). */
class ScopedFlushDenormals
{
public:
   #if defined (LUFSMAXX_TOOLS_FLUSH_MXCSR)
    static constexpr bool supported = true;
    ScopedFlushDenormals() noexcept : saved_ (_mm_getcsr())     { _mm_setcsr (saved_ | 0x8040u); }     // FTZ | DAZ
    ~ScopedFlushDenormals() noexcept                            { _mm_setcsr (saved_); }
   #elif defined (LUFSMAXX_TOOLS_FLUSH_FPCR)
    static constexpr bool supported = true;
    ScopedFlushDenormals() noexcept : saved_ (readFpcr())       { writeFpcr (saved_ | (std::uint64_t { 1 } << 24)); }   // FZ
    ~ScopedFlushDenormals() noexcept                            { writeFpcr (saved_); }
   #else
    static constexpr bool supported = false;
    ScopedFlushDenormals() noexcept {}
    ~ScopedFlushDenormals() noexcept {}
   #endif

    ScopedFlushDenormals (const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator= (const ScopedFlushDenormals&) = delete;

private:
   #if defined (LUFSMAXX_TOOLS_FLUSH_MXCSR)
    unsigned int saved_;
   #elif defined (LUFSMAXX_TOOLS_FLUSH_FPCR)
    static std::uint64_t readFpcr() noexcept
    {
        std::uint64_t value;
        __asm__ __volatile__ ("mrs %0, fpcr" : "=r" (value));
        return value;
    }
    static void writeFpcr (std::uint64_t value) noexcept
    {
        __asm__ __volatile__ ("msr fpcr, %0" : : "r" (value));
    }
    std::uint64_t saved_;
   #endif
};

} // namespace lufsmaxx::tools
