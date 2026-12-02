#pragma once

#include <vector>

#include "lufsmaxx/Envelope.h"
#include "lufsmaxx/PsychoModel.h"
#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/DelayLine.h"
#include "lufsmaxx/util/Fft.h"
#include "lufsmaxx/util/HannSmoother.h"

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
    /** Up to the next hop boundary: demand, candidate banks, delayed audio into the rings, index out. */
    void runSegment (const float* const* x, int offset, int numSamples, float* indexOut) noexcept;
    /** Called after every H-th sample: updates the masks and, if anything was limited, the decision. */
    void endOfHop() noexcept;
    /** Windows the last N samples of one ring row, transforms them into (re, im) and returns sum |X|^2. */
    double transformRow (const float* row, float* re, float* im) noexcept;
    /** Fractional index from the per-candidate distortion sums in ratioSum_. */
    float decide() noexcept;

    SelectorTuning tuning_;
    int numChannels_ = 0;
    int numCandidates_ = 0;         ///< K
    int frameSize_ = 0;             ///< N
    int hopSize_ = 0;               ///< H = N/4
    int bankLatency_ = 0;           ///< Le
    int numBands_ = 0;
    int latency_ = 0;
    float lowest_ = 0.0f;           ///< indexFloor limited to [0, K-1]; also the index before any decision

    std::vector<EnvelopeBank> bank_;        ///< one per analysis channel
    std::vector<DelayLine> delay_;          ///< aligns the audio with the bank gains (Le)
    std::vector<PsychoModel> psycho_;       ///< one per analysis channel
    RealFft fft_;
    HannSmoother smoother_;                 ///< 2H+1, smooths the held decisions

    std::vector<float> window_;             ///< periodic Hann, N
    std::vector<float> ring_;               ///< per channel K+1 rows of N: delayed input, then candidate 0..K-1 outputs
    std::vector<float> demand_;             ///< per channel H: demand of the current segment
    std::vector<float> delayed_;            ///< per channel H: input of the current segment, then delayed by Le
    std::vector<float> frame_;              ///< N: windowed frame
    std::vector<float> xRe_, xIm_;          ///< N/2+1: spectrum of the delayed input
    std::vector<float> yRe_, yIm_;          ///< N/2+1: spectrum of one candidate output
    std::vector<float> power_;              ///< N/2+1: |X|^2, then the distortion spectrum of one candidate
    std::vector<float> mask_;               ///< numBands
    std::vector<float> bands_;              ///< numBands: distortion per band
    std::vector<double> ratioSum_;          ///< K: R_k, distortion-to-mask summed over bands and channels
    std::vector<double> score_;             ///< K: scratch for decide()

    // Controls as set, and the link mode in force for the current hop.
    float character_ = 2.0f;
    int style_ = 1;
    bool linked_ = true;
    bool activeLinked_ = true;

    // Streaming state.
    int ringPos_ = 0;               ///< oldest ring sample, and where the next one goes
    int hopCount_ = 0;              ///< samples since the last hop boundary (counted from reset())
    int sinceDemand_ = 0;           ///< samples since a positive demand last entered a bank (saturates at N)
    float held_ = 0.0f;             ///< the decision in force
};

} // namespace lufsmaxx
