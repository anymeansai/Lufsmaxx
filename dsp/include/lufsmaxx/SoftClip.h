#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

struct SoftClipTuning
{
    /** Per shape (0 Low, 1 Mid, 2 High): the wet path is linear with gain `drive` until its output
        reaches `kneeStart`, then bends smoothly to exactly 1.0 (zero slope) and stays there. */
    float drive[3] = { 1.25f, 1.5f, 2.0f };
    float kneeStart[3] = { 0.75f, 0.5f, 0.0f };
    /** Knee polynomial p(t) on t in [0, 2], p(0)=0, p'(0)=1, p(2)=1, p'(2)=0, as coefficients of t^1..t^10.
        Default: the quadratic t - t^2/4. */
    float kneePoly[10] = { 1.0f, -0.25f, 0, 0, 0, 0, 0, 0, 0, 0 };

    int halfbandTaps1 = 63;         ///< outer 2x stage (base <-> 2x), odd
    int halfbandTaps2 = 23;         ///< inner 2x stage (2x <-> 4x), odd
    float halfbandAttenDb = 80.0f;  ///< Kaiser design attenuation
    float switchFadeSec = 0.02f;    ///< on/off crossfade
    float paramSmoothSec = 0.01f;   ///< smoothing of mix and shape changes

    template <class V> void visit (V&& v)
    {
        v ("drive", drive, 3); v ("kneeStart", kneeStart, 3); v ("kneePoly", kneePoly, 10);
        v ("halfbandTaps1", halfbandTaps1); v ("halfbandTaps2", halfbandTaps2); v ("halfbandAttenDb", halfbandAttenDb);
        v ("switchFadeSec", switchFadeSec); v ("paramSmoothSec", paramSmoothSec);
    }
};

/** 4x oversampled soft clipper with mix. Ceiling 1.0. Latency is fixed, on or off.
    Off: a pure delay of latency() samples (bit-exact copy of the input). */
class SoftClip
{
public:
    void prepare (double sampleRate, int numChannels, int maxBlockSize, const SoftClipTuning& tuning);
    void reset();
    int latency() const noexcept;
    /** mix 0..1, shape 0..2. */
    void setParams (bool on, float mix, int shape) noexcept;
    void process (float* const* io, int numSamples) noexcept;
    /** The static wet curve y = f(x) for shape s, at the oversampled rate (for tests and fitting). */
    static float shape (float x, int s, const SoftClipTuning& tuning) noexcept;

private:
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
};

} // namespace lufsmaxx
