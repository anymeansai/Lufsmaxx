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
    float frameSec = 0.04f;             ///< analysis frame: smallest power of two >= frameSec*fb (fb = fs / rateFactor(fs)); hop = frame/4

    float toleranceDbAtZero = 6.0f;     ///< tolerated noise-to-mask ratio (dB) at Character 0
    float toleranceDbPerUnit = -2.0f;   ///< change of that tolerance per Character unit
    float slowPenaltyDbPerStep = 0.6f;  ///< each slower candidate must be this much cleaner to win
    float indexFloor = 0.0f;            ///< the index never goes below this (scaled by tonality, below)

    /** Tonal floor: the floor in force is indexFloor * (1 - mix + mix * t^floorTonalityExponent),
        mix = floorTonalityMix (0: the constant floor, 1: fully tonality-dependent). t is the tonality
        of the input: the spectral flatness (dB) of each frame between floorLowHz and floorHighHz,
        mapped from floorNoiseFlatnessDb (t = 0) to floorToneFlatnessDb (t = 1), limited to [0, 1] and
        smoothed over frames by a one-pole of floorSmoothSec. */
    float floorTonalityMix = 0.0f;
    float floorLowHz = 100.0f;
    float floorHighHz = 8000.0f;
    float floorNoiseFlatnessDb = -3.0f;
    float floorToneFlatnessDb = -30.0f;
    float floorSmoothSec = 0.1f;
    float floorTonalityExponent = 1.0f;

    /** Sustain lift: the longer limiting goes on, the slower the candidates the index is held to, and
        more so at a higher Character. The floor is raised by
        sustainLift * (character / 10)^sustainLiftCurve * s * w,
        where w is the floor's own tonality weight (1 - mix + mix * t^floorTonalityExponent, so noise
        gets no lift when mix is 1) and s (0..1) follows whether each hop held any limiting: towards 1
        with sustainRiseSec while hops do, towards 0 with sustainFallSec while they do not. Unlike the
        floor, the lift is a soft bound: the Style cap compresses it like any decision.
        sustainLift = 0 (the default) gives no lift. */
    float sustainLift = 0.0f;
    float sustainLiftCurve = 1.0f;
    float sustainRiseSec = 0.1f;
    float sustainFallSec = 0.5f;

    /** Style cap: indices above cap are compressed, f = cap + capSlope * (f - cap).
        cap = (K-1) * clamp(capBase[style] + capPerCharacter[style] * character, 0, 1). */
    float capBase[4] = { 1.0f, 0.6f, 0.35f, 0.15f };
    float capPerCharacter[4] = { 0.0f, 0.04f, 0.04f, 0.02f };
    float capSlope = 0.5f;

    /** Above 50 kHz the analysis runs at fb = fs / rateFactor(fs) (44.1 or 48 kHz). The decimation
        filter keeps 0 .. decimateBandHz free of aliases (folded content may land between there and
        fb/2, where the ear model gives it little weight) and attenuates the rest by this much. */
    float decimateBandHz = 20000.0f;
    float decimateAttenuationDb = 60.0f;

    template <class V> void visit (V&& v)
    {
        v ("frameSec", frameSec); v ("toleranceDbAtZero", toleranceDbAtZero);
        v ("toleranceDbPerUnit", toleranceDbPerUnit); v ("slowPenaltyDbPerStep", slowPenaltyDbPerStep);
        v ("indexFloor", indexFloor); v ("capBase", capBase, 4); v ("capPerCharacter", capPerCharacter, 4);
        v ("capSlope", capSlope); v ("decimateBandHz", decimateBandHz); v ("decimateAttenuationDb", decimateAttenuationDb);
        v ("floorTonalityMix", floorTonalityMix); v ("floorLowHz", floorLowHz); v ("floorHighHz", floorHighHz);
        v ("floorNoiseFlatnessDb", floorNoiseFlatnessDb); v ("floorToneFlatnessDb", floorToneFlatnessDb);
        v ("floorSmoothSec", floorSmoothSec); v ("floorTonalityExponent", floorTonalityExponent);
        v ("sustainLift", sustainLift); v ("sustainLiftCurve", sustainLiftCurve);
        v ("sustainRiseSec", sustainRiseSec); v ("sustainFallSec", sustainFallSec);
    }
};

/** Picks the envelope speed, one fractional index per sample, shared by all channels and bands.
    See docs/DESIGN.md, "SpeedSelector". Block-size invariant, no allocation in process().

    The analysis (candidate banks, transforms, ear model) runs at the base rate fb, so its cost per
    second is the same at every sample rate, and the transforms of one frame are spread over the hop
    that follows it, so no single call carries all of them. The index output runs at the full rate. */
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
    /** Sanitised, low-passed full-rate input -> every R-th sample into delayed_. Returns how many base
        samples it took. */
    int decimate (const float* const* x, int offset, int numSamples) noexcept;
    /** Up to the next hop boundary or unit start: decimation, demand, candidate banks, delayed audio
        into the rings, index out. numSamples counts full-rate samples. */
    void runSegment (const float* const* x, int offset, int numSamples, float* indexOut) noexcept;
    /** Called after every full-rate hop: takes the decision of the frame analysed during the hop that
        just ended, then hands the frame that just ended to the units. */
    void endOfHop() noexcept;
    /** Unit u of the pending frame: channel u / (K+1); row 0 is the input (transform and mask),
        row k+1 candidate k (transform and distortion-to-mask ratio, only while limiting). */
    void runUnit (int unit) noexcept;
    /** Full-rate position in the hop at which unit u runs: spread evenly over the hop. */
    int unitStart (int unit) const noexcept;
    /** Windows the pending frame of one ring row, transforms it into (re, im) and returns sum |X|^2. */
    double transformRow (const float* row, float* re, float* im) noexcept;
    /** Fractional index from the per-candidate distortion sums in ratioSum_. */
    float decide() noexcept;
    /** Called from each channel's input unit: adds its power spectrum between the tonal-floor bins to
        tonalPower_; the last channel's then turns the sum into the frame's tonality and smooths it. */
    void addTonality (int channel) noexcept;
    /** The floor's tonality weight w = 1 - mix + mix * t^exponent, in [0, 1]. */
    double tonalWeight() const noexcept;
    /** The floor in force for the current tonality, before it is limited to [0, K-1]. */
    double floorInForce() const noexcept;
    /** liftScale_ for the controls and tuning in force. */
    void updateLiftScale() noexcept;
    /** The sustain lift in force, >= 0: sustainLift * (character / 10)^sustainLiftCurve * s * w. */
    double liftInForce() const noexcept;

    SelectorTuning tuning_;
    int numChannels_ = 0;
    int numCandidates_ = 0;         ///< K
    int factor_ = 1;                ///< R = rateFactor(fs): full-rate samples per base-rate sample
    int frameSize_ = 0;             ///< N, base-rate samples
    int hopSize_ = 0;               ///< H = N/4, base-rate samples
    int fullHop_ = 0;               ///< R * H, full-rate samples
    int ringSize_ = 0;              ///< 2N: the pending frame stays whole while the next hop is written
    int bankLatency_ = 0;           ///< Le, base-rate samples
    int numBands_ = 0;
    int numUnits_ = 0;              ///< channels * (K+1)
    int latency_ = 0;
    float lowest_ = 0.0f;           ///< the lowest floor any tonality can give, limited to [0, K-1]
    float startIndex_ = 0.0f;       ///< indexFloor limited to [0, K-1]: the index before any decision
    double floorMix_ = 0.0;         ///< floorTonalityMix limited to [0, 1]
    double floorExponent_ = 1.0;    ///< floorTonalityExponent, at least 0
    int tonalLo_ = 0;               ///< first bin of the tonality band (never DC)
    int tonalCount_ = 0;            ///< bins in the tonality band; 0 leaves the tonality at 1
    double tonalCoeff_ = 0.0;       ///< one-pole coefficient per hop of the tonality smoothing
    double liftMax_ = 0.0;          ///< sustainLift limited to [0, K-1]
    double liftCurve_ = 1.0;        ///< sustainLiftCurve, at least 0
    double liftScale_ = 0.0;        ///< liftMax_ * (character / 10)^liftCurve_ for the controls in force
    double sustainRise_ = 0.0;      ///< sustain follower: share of the way kept per hop while hops hold limiting
    double sustainFall_ = 0.0;      ///< the same while they do not

    std::vector<float> decimTaps_;          ///< low-pass before taking every R-th sample (odd length; empty for R = 1)
    std::vector<float> decimHistory_;       ///< per channel the last taps inputs, stored twice so every window is contiguous
    std::vector<EnvelopeBank> bank_;        ///< one per analysis channel
    std::vector<DelayLine> delay_;          ///< aligns the audio with the bank gains (Le)
    std::vector<PsychoModel> psycho_;       ///< one per analysis channel
    RealFft fft_;
    HannSmoother smoother_;                 ///< 2H+1, smooths the held decisions

    std::vector<float> window_;             ///< periodic Hann, N
    std::vector<float> ring_;               ///< per channel K+1 rows of 2N: delayed input, then candidate 0..K-1 outputs
    std::vector<float> demand_;             ///< per channel H: demand of the current segment
    std::vector<float> delayed_;            ///< per channel H: base-rate input of the current segment, then delayed by Le
    std::vector<float> frame_;              ///< N: windowed frame
    std::vector<float> xRe_, xIm_;          ///< N/2+1: spectrum of the delayed input
    std::vector<float> yRe_, yIm_;          ///< N/2+1: spectrum of one candidate output
    std::vector<float> power_;              ///< N/2+1: |X|^2, then the distortion spectrum of one candidate
    std::vector<float> mask_;               ///< numBands
    std::vector<float> bands_;              ///< numBands: distortion per band
    std::vector<double> ratioSum_;          ///< K: R_k, distortion-to-mask summed over bands and channels
    std::vector<double> score_;             ///< K: scratch for decide()
    std::vector<float> tonalPower_;         ///< tonalCount_: input power over the tonality band, summed over channels

    // Controls as set, and the link mode in force for the current hop.
    float character_ = 2.0f;
    int style_ = 1;
    bool linked_ = true;
    bool activeLinked_ = true;

    // Streaming state.
    int ringPos_ = 0;               ///< where the next ring sample goes
    int hopCount_ = 0;              ///< full-rate samples since the last hop boundary (counted from reset())
    int decimPos_ = 0;              ///< where the next input goes in the decimation history
    int decimPhase_ = 0;            ///< full-rate samples since the last base-rate sample was taken, 0 .. R-1
    int sinceDemand_ = 0;           ///< base-rate samples since a positive demand last entered a bank (saturates at N)
    float held_ = 0.0f;             ///< the decision in force
    double tonality_ = 1.0;         ///< smoothed tonality t; 1 until material has been analysed, held through silence
    double sustain_ = 0.0;          ///< sustain follower s, 0..1: how long limiting has been going on

    // The frame being analysed during the current hop.
    int frameStart_ = 0;            ///< ring position of its oldest sample
    int nextUnit_ = 0;              ///< next unit to run; numUnits_ when none is pending
    bool pendingLimiting_ = false;  ///< anything was limited in it: the candidates are scored
    double energyX_ = 0.0;          ///< sum |X|^2 of the input row of the channel being scored
};

} // namespace lufsmaxx
