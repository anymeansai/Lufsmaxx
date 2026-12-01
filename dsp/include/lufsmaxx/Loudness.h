#pragma once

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
    std::vector<double> state_;     // implementer: replace with real members
};

} // namespace lufsmaxx
