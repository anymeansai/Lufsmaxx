#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

struct CrossoverTuning
{
    float freqHz[3] = { 120.0f, 1000.0f, 6000.0f };  ///< nominal band edges
    float widthOct = 1.5f;      ///< width of each transition, in octaves (wider = gentler slopes)
    int taps48k = 1023;         ///< FIR length at 44.1/48 kHz (odd); multiplied by rateFactor (minus rounding to odd)
    float kaiserBeta = 8.0f;    ///< window applied to the designed FIRs

    template <class V> void visit (V&& v)
    {
        v ("freqHz", freqHz, 3); v ("widthOct", widthOct); v ("taps48k", taps48k); v ("kaiserBeta", kaiserBeta);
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
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
};

} // namespace lufsmaxx
