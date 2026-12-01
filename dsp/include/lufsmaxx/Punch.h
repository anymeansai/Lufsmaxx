#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

struct PunchTuning
{
    float maxBoostDb = 6.0f;        ///< boost at amount 1.0 for a full transient
    float fastSec = 0.001f;         ///< fast level follower
    float slowSec = 0.05f;          ///< slow level follower
    float holdSec = 0.015f;         ///< how long the boost lasts after an attack
    float lookaheadSec = 0.002f;    ///< the boost starts this long before the attack
    float sensitivityDb = 3.0f;     ///< fast/slow difference (dB) where the boost starts
    float rangeDb = 9.0f;           ///< fast/slow difference span over which the boost reaches full

    template <class V> void visit (V&& v)
    {
        v ("maxBoostDb", maxBoostDb); v ("fastSec", fastSec); v ("slowSec", slowSec); v ("holdSec", holdSec);
        v ("lookaheadSec", lookaheadSec); v ("sensitivityDb", sensitivityDb); v ("rangeDb", rangeDb);
    }
};

/** Transient emphasis: a short, bounded boost on attacks, linked across channels.
    Latency is fixed (the look-ahead). Off or amount 0: a pure delay. */
class Punch
{
public:
    void prepare (double sampleRate, int numChannels, int maxBlockSize, const PunchTuning& tuning);
    void reset();
    int latency() const noexcept;
    /** amount 0..2. */
    void setParams (bool on, float amount) noexcept;
    void process (float* const* io, int numSamples) noexcept;

private:
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
};

} // namespace lufsmaxx
