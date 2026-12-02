#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/Fft.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

struct CrossoverTuning
{
    float freqHz[3] = { 120.0f, 1000.0f, 6000.0f };  ///< nominal band edges
    float widthOct = 1.5f;      ///< width of each transition, in octaves (wider = gentler slopes)
    int taps48k = 1023;         ///< FIR length at 44.1/48 kHz (odd); multiplied by rateFactor (minus rounding to odd)
    float kaiserBeta = 8.0f;    ///< window applied to the designed FIRs
    int partition48k = 256;     ///< FFT partition size at 44.1/48 kHz (power of two); multiplied by rateFactor. Adds to the latency.

    template <class V> void visit (V&& v)
    {
        v ("freqHz", freqHz, 3); v ("widthOct", widthOct); v ("taps48k", taps48k); v ("kaiserBeta", kaiserBeta);
        v ("partition48k", partition48k);
    }
};

/** Linear-phase 4-band split. The bands sum to the input delayed by latency(), to float rounding.
    Block-size invariant, no allocation in process(). */
class Crossover
{
public:
    void prepare (double sampleRate, int numChannels, int maxBlockSize, const CrossoverTuning& tuning);
    void reset();
    int latency() const noexcept;
    /** x[ch][n] in; bands[band][ch][n] out (band 0 = lowest). Buffers must not alias. */
    void process (const float* const* x, float* const* const* bands, int numSamples) noexcept;
    /** Magnitude response of band b at frequency hz (for tests, meters and fitting). */
    float magnitude (int band, float hz) const noexcept;

private:
    /** One low-pass per band edge; the bands are differences of their outputs. */
    static constexpr int kNumFilters = kNumBands - 1;

    /** Filters one complete partition of a channel and leaves the four band blocks in bandOut_. */
    void runPartition (int channel) noexcept;
    /** Real (zero-phase) frequency response of low-pass `filter`, its delay of centre_ taken out. */
    double zeroPhaseResponse (int filter, double radiansPerSample) const noexcept;

    RealFft fft_;                   // size 2 * partition_

    double sampleRate_ = 0.0;
    int numChannels_ = 0;
    int taps_ = 0;                  // N, odd
    int centre_ = 0;                // (N - 1) / 2: the group delay of every filter
    int partition_ = 0;             // P: input is filtered in blocks of this many samples
    int numPartitions_ = 0;         // K = ceil (N / P)
    int bins_ = 0;                  // P + 1 values per spectrum
    int historyLength_ = 0;         // input samples kept per channel
    int latency_ = 0;               // centre_ + partition_

    int fill_ = 0;                  // input samples collected toward the next partition
    int newest_ = 0;                // slot of the newest spectrum in the spectrum delay line

    // Fixed after prepare().
    std::vector<float> halfTaps_;               // [filter][0 .. centre_]: tap centre_ + m (the other half mirrors it)
    std::vector<float> filterRe_, filterIm_;    // [filter][partition][bin]: spectra of the tap partitions

    // State.
    std::vector<float> history_;                // [channel][historyLength_]: newest input at the end
    std::vector<float> lineRe_, lineIm_;        // [channel][slot][bin]: spectra of the last K input frames
    std::vector<float> bandOut_;                // [channel][band][partition_]: results of the last partition

    // Scratch for runPartition().
    std::vector<float> sumRe_, sumIm_;          // bins_ each
    std::vector<float> timeA_, timeB_;          // 2 * partition_ each
};

} // namespace lufsmaxx
