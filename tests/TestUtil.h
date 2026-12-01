#pragma once
// Minimal test helpers shared by every module test. No external test framework.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace testutil {

inline int& failures() { static int n = 0; return n; }
inline int& checks() { static int n = 0; return n; }

#define CHECK(cond) \
    do { ++testutil::checks(); if (! (cond)) { ++testutil::failures(); \
         std::printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (false)

#define CHECK_MSG(cond, ...) \
    do { ++testutil::checks(); if (! (cond)) { ++testutil::failures(); \
         std::printf ("FAIL %s:%d: %s -- ", __FILE__, __LINE__, #cond); std::printf (__VA_ARGS__); std::printf ("\n"); } } while (false)

#define CHECK_NEAR(a, b, tol) \
    do { ++testutil::checks(); const double _a = (a), _b = (b), _t = (tol); if (! (std::abs (_a - _b) <= _t)) { ++testutil::failures(); \
         std::printf ("FAIL %s:%d: %s = %.9g, expected %.9g +- %.3g\n", __FILE__, __LINE__, #a, _a, _b, _t); } } while (false)

/** Call at the end of main(): prints a summary and returns the process exit code. */
inline int finish (const char* name)
{
    std::printf ("%s: %d checks, %d failures\n", name, checks(), failures());
    return failures() == 0 ? 0 : 1;
}

/** Counts heap allocations made while armed (implemented in AllocGuard.cpp, which replaces operator new).
    Usage: { testutil::AllocGuard g; module.process (...); CHECK (g.count() == 0); } */
class AllocGuard
{
public:
    AllocGuard();
    ~AllocGuard();
    long count() const;
private:
    long start_;
};

/** Deterministic test signals. */
inline std::vector<float> noise (int n, uint32_t seed = 1, float amp = 1.0f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-amp, amp);
    std::vector<float> x (static_cast<size_t> (n));
    for (auto& v : x) v = d (rng);
    return x;
}

inline std::vector<float> sine (int n, double freq, double fs, float amp = 1.0f, double phase = 0.0)
{
    std::vector<float> x (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        x[static_cast<size_t> (i)] = amp * static_cast<float> (std::sin (2.0 * 3.141592653589793 * freq * i / fs + phase));
    return x;
}

/** Splits `total` samples into pseudo-random block sizes in [1, maxBlock] and calls fn(offset, n) for each. */
inline void forRandomBlocks (int total, int maxBlock, uint32_t seed, const std::function<void (int, int)>& fn)
{
    std::mt19937 rng (seed);
    int pos = 0;
    while (pos < total)
    {
        int n = 1 + static_cast<int> (rng() % static_cast<uint32_t> (maxBlock));
        if (rng() % 7 == 0) n = 1;
        if (n > total - pos) n = total - pos;
        fn (pos, n);
        pos += n;
    }
}

/** True if a and b are bit-identical. */
inline bool identical (const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (! (a[i] == b[i] || (std::isnan (a[i]) && std::isnan (b[i])))) return false;
    return true;
}

inline double maxAbs (const std::vector<float>& x)
{
    double m = 0.0;
    for (float v : x) m = std::max (m, static_cast<double> (std::abs (v)));
    return m;
}

inline double toDb (double lin) { return lin > 1e-30 ? 20.0 * std::log10 (lin) : -600.0; }

} // namespace testutil
