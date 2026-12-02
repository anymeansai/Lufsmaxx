#pragma once

#include <cstdint>
#include <vector>

#include "lufsmaxx/Settings.h"

namespace lufsmaxx {

/** ITU-R BS.1770-4 loudness meter: momentary (400 ms), short-term (3 s), gated integrated,
    plus maximum true peak (4x). For the plug-in's meters; not part of the audio path.
    process() is real-time safe; readings can be fetched from the same thread at any time. */
class LoudnessMeter
{
public:
    void prepare (double sampleRate, int numChannels);
    /** Clears everything, including the integrated measurement. */
    void reset();
    void process (const float* const* x, int numSamples) noexcept;

    float momentaryLufs() const noexcept;       ///< -inf reported as -100
    float shortTermLufs() const noexcept;
    float integratedLufs() const noexcept;
    float maxTruePeakDb() const noexcept;       ///< dBTP, -100 if nothing measured

private:
    // The unit test reads coefficients and filter states through this (defined in the test only).
    friend struct LoudnessMeterTestAccess;

    static constexpr float kFloor = -100.0f;        // lowest reading, LUFS or dBTP
    static constexpr int kTruePeakTaps = 12;        // interpolator taps per phase
    static constexpr int kMaxTruePeakPhases = 3;    // interpolated points per sample at 4x; the sample itself is the fourth

    /** y = b0 x + b1 x[-1] + b2 x[-2] - a1 y[-1] - a2 y[-2] */
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    struct Channel
    {
        double shelfS1 = 0.0, shelfS2 = 0.0;        // K-weighting states (transposed direct form II)
        double highPassS1 = 0.0, highPassS2 = 0.0;
        double sumSquares = 0.0;                    // K-weighted energy of the sub-block being filled
        float history[2 * kTruePeakTaps] = {};      // last inputs, each written twice so a window is always contiguous
    };

    static Biquad bilinear (double cornerHz, double q, double gainHigh, double gainMid, double gainLow, double sampleRate) noexcept;
    void measureLoudness (Channel& c, const float* x, int numSamples) noexcept;
    void measureTruePeak (Channel& c, const float* x, int numSamples) noexcept;
    void finishSubBlock() noexcept;
    void addGatingBlock (double energy) noexcept;

    Biquad shelf_, highPass_;
    Channel channels_[kMaxChannels];
    int numChannels_ = 0;                   // 0 until prepare(): process() then does nothing

    // 100 ms sub-blocks: channel-summed mean square, newest 3 s kept in a ring.
    std::vector<double> subBlocks_;
    double subBlockScale_ = 0.0;            // 1 / subBlockLength_
    int subBlockLength_ = 0;                // samples
    int subBlockFill_ = 0;                  // samples in the sub-block being filled
    int subBlockPos_ = 0;                   // ring slot the next finished sub-block goes to
    int subBlockCount_ = 0;                 // finished sub-blocks since reset, saturating at the ring size

    // Gated integration: gating blocks above the absolute gate, binned by loudness.
    std::vector<double> binEnergy_;         // exact sum of the block energies in each bin
    std::vector<std::uint64_t> binCount_;
    double gatedEnergy_ = 0.0;              // totals over all bins, for the relative threshold
    std::uint64_t gatedCount_ = 0;
    int highestBin_ = -1;                   // highest bin in use, so the scan can stop early

    // True peak.
    float interpolator_[kMaxTruePeakPhases][kTruePeakTaps] = {};
    int numPhases_ = 0;                     // interpolated points per input sample (0 = sample peak only)
    int historyPos_ = 0;
    float peak_ = 0.0f;                     // largest magnitude since reset, linear

    float momentary_ = kFloor;
    float shortTerm_ = kFloor;
    float integrated_ = kFloor;
};

} // namespace lufsmaxx
