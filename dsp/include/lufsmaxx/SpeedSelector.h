#pragma once

#include <vector>

#include "lufsmaxx/Envelope.h"
#include "lufsmaxx/PsychoModel.h"
#include "lufsmaxx/Settings.h"

namespace lufsmaxx {

struct SelectorTuning
{
    float frameSec = 0.04f;             ///< analysis frame: smallest power of two >= frameSec*fs; hop = frame/4

    float toleranceDbAtZero = 6.0f;     ///< tolerated noise-to-mask ratio (dB) at Character 0
    float toleranceDbPerUnit = -2.0f;   ///< change of that tolerance per Character unit
    float slowPenaltyDbPerStep = 0.6f;  ///< each slower candidate must be this much cleaner to win
    float indexFloor = 0.0f;            ///< the index never goes below this

    /** Style cap: indices above cap are compressed, f = cap + capSlope * (f - cap).
        cap = (K-1) * clamp(capBase[style] + capPerCharacter[style] * character, 0, 1). */
    float capBase[4] = { 1.0f, 0.6f, 0.35f, 0.15f };
    float capPerCharacter[4] = { 0.0f, 0.04f, 0.04f, 0.02f };
    float capSlope = 0.5f;

    template <class V> void visit (V&& v)
    {
        v ("frameSec", frameSec); v ("toleranceDbAtZero", toleranceDbAtZero);
        v ("toleranceDbPerUnit", toleranceDbPerUnit); v ("slowPenaltyDbPerStep", slowPenaltyDbPerStep);
        v ("indexFloor", indexFloor); v ("capBase", capBase, 4); v ("capPerCharacter", capPerCharacter, 4);
        v ("capSlope", capSlope);
    }
};

/** Picks the envelope speed, one fractional index per sample, shared by all channels and bands.
    See docs/DESIGN.md, "SpeedSelector". Block-size invariant, no allocation in process(). */
class SpeedSelector
{
public:
    void prepare (double sampleRate, int numChannels, int maxBlockSize, const SpeedFamilyTuning& family,
                  const SelectorTuning& selector, const PsychoTuning& psycho);
    void reset();
    /** indexOut[n] written at call time t describes input sample t - latency(). */
    int latency() const noexcept;
    /** character 0..10, style 0..3. linked: analyse the per-sample maximum over channels as one signal. */
    void setControls (float character, int style, bool linked) noexcept;
    /** x: unity-ceiling domain (limiting needed where |x| > 1). */
    void process (const float* const* x, int numSamples, float* indexOut) noexcept;

private:
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
};

} // namespace lufsmaxx
