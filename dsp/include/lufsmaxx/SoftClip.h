#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/DelayLine.h"
#include "lufsmaxx/util/Math.h"
#include "lufsmaxx/util/Oversampler.h"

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
    // How the pieces fit together (the details are in SoftClip.cpp):
    //
    //   in --+--> Oversampler4x up --> curve and mix at 4x --> Oversampler4x down --> processed --+
    //        |                                                                                    x-fade --> out
    //        +--> DelayLine (latency) --> clean ---------------------------------------------------+
    //
    // The clean path always runs. The processed path runs while the stage is on or fading and
    // stands still while it is off. Switching on from fully off first lets the cleared filters fill
    // up behind a closed fade (twice the latency, which is all the memory they have), so the fade
    // then opens on a processed signal that is already exact.

    /** The values a change of settings glides between, one step per 4x-rate sample. Double: a float
        one-pole stops short of its target by a visible margin. */
    struct Glide
    {
        double mix = 0.0;
        double drive = 1.0;
        double kneeStart = 0.0;
    };

    void updateTargets() noexcept;
    void processChunk (float* const* io, int offset, int n) noexcept;
    /** Curve and mix in place on `count` 4x-rate samples; advances `glide` toward the targets. */
    void shapeBlock (float* u, int count, Glide& glide) const noexcept;

    // --- Fixed by prepare() ---
    SoftClipTuning tuning_;
    int numCh_ = 0;
    int maxBlock_ = 0;              ///< largest piece handed to the oversampler; 0 = not prepared
    int latency_ = 0;               ///< the oversampler's round-trip delay
    int warmLength_ = 0;            ///< samples the cleared filters need before their output is exact
    int fadeLength_ = 1;            ///< samples an on/off crossfade takes
    int polyOrder_ = 0;             ///< knee polynomial terms up to the last non-zero one
    double glideCoeff_ = 1.0;       ///< one-pole coefficient per 4x-rate sample

    // --- Set by the user ---
    bool on_ = false;
    float mix_ = 0.0f;              ///< already limited to 0..1
    int shape_ = 0;                 ///< already limited to a valid index
    Glide target_;                  ///< what mix_ and shape_ ask for

    // --- Running state ---
    Oversampler4x oversampler_[kMaxChannels];
    DelayLine delay_[kMaxChannels]; ///< the clean signal, late by the latency
    std::vector<float> up_;         ///< one channel at the 4x rate
    std::vector<float> wet_;        ///< one channel of the processed signal, while a crossfade needs both
    std::vector<float> weight_;     ///< crossfade weight of the processed signal, per sample of a chunk

    /** False until the first sample after prepare() or reset(). That sample starts from the settings
        as they are: a render that begins with the clipper on does not fade it in. */
    bool primed_ = false;
    bool running_ = false;          ///< the processed path is live (warming up, fading or fully on)
    int warm_ = 0;                  ///< warm-up samples still to go before the fade may open
    int fadePos_ = 0;               ///< crossfade position: 0 = clean .. fadeLength_ = processed
    Glide current_;                 ///< where the glide has got to
};

} // namespace lufsmaxx
