#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

struct AllocatorTuning
{
    float weight[kNumBands] = { 1.0f, 1.0f, 1.0f, 1.0f };   ///< share of the ceiling each band may claim

    template <class V> void visit (V&& v) { v ("weight", weight, kNumBands); }
};

/** Per-sample sharing of one ceiling among the bands of one channel. Stateless.
    See docs/DESIGN.md, "BandAllocator". */
class BandAllocator
{
public:
    /** bands[b][n]: signed band samples. ceiling: per-sample linear ceiling, or nullptr for 1.0.
        demandDb[b][n] >= 0: reduction that band b needs at sample n.
        Guarantee: applying the demands exactly, |sum_b bands[b][n] * 10^(-demandDb[b][n]/20)| <= ceiling[n]
        (to float rounding), and a band is only reduced when the sum overshoots. */
    static void process (const float* const* bands, const float* ceiling, float* const* demandDb,
                         int numSamples, const AllocatorTuning& tuning) noexcept;
};

struct LinkTuning
{
    float fastAttackSec = 0.001f;   ///< transient detector: fast envelope rise
    float fastReleaseSec = 0.05f;   ///< transient detector: fast envelope fall
    float slowSec = 0.15f;          ///< transient detector: slow envelope
    float ratioLo = 1.8f;           ///< fast/slow ratio where the transient weight starts
    float ratioHi = 3.5f;           ///< fast/slow ratio where the transient weight reaches 1

    template <class V> void visit (V&& v)
    {
        v ("fastAttackSec", fastAttackSec); v ("fastReleaseSec", fastReleaseSec); v ("slowSec", slowSec);
        v ("ratioLo", ratioLo); v ("ratioHi", ratioHi);
    }
};

/** 0..1 per sample: how transient the programme is right now (fast against slow level follower of sum |x|). */
class TransientDetector
{
public:
    void prepare (double sampleRate, const LinkTuning& tuning);
    void reset();
    void process (const float* const* x, int numChannels, int numSamples, float* weightOut) noexcept;

private:
    float aUp_ = 0, aDown_ = 0, aSlow_ = 0, lo_ = 1.8f, hi_ = 3.5f;
    float scale_ = 1.0f / 1.5f;     ///< 1 / (hi_ - lo_), set in prepare()
    float fast_ = 0, slow_ = 0;
};

/** Moves each channel's demand toward the largest demand across channels. Stateless.
    link = sustainLink + transientWeight[n] * (transientLink - sustainLink); 1 = fully linked, 0 = independent.
    d[ch][n] += link * (max(0, max_ch d[ch][n]) - d[ch][n]).  transientWeight may be nullptr (weight 0). */
struct StereoLinker
{
    static void process (float* const* demandDb, int numChannels, int numSamples, float sustainLink,
                         float transientLink, const float* transientWeight) noexcept;
};

} // namespace lufsmaxx
