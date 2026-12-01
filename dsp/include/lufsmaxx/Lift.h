#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

struct LiftTuning
{
    float fullBelowDb = -20.0f;     ///< detector level (dB re ceiling) below which the full lift applies
    float noneAboveDb = -1.0f;      ///< level at and above which no lift applies
    float curve = 1.0f;             ///< taper shape between the two levels (1 = raised cosine in dB)
    float lookaheadSec = 0.005f;
    float attackSec = 0.002f;       ///< how fast the lift is pulled back when the level rises
    float releaseFastSec = 0.05f;   ///< return of the lift after short peaks
    float releaseSlowSec = 0.25f;   ///< return of the lift after sustained loud passages
    float sustainSec = 0.15f;       ///< time scale that separates "short" from "sustained"
    float gainSmoothSec = 0.03f;    ///< smoothing of amount changes
    float switchFadeSec = 0.02f;

    template <class V> void visit (V&& v)
    {
        v ("fullBelowDb", fullBelowDb); v ("noneAboveDb", noneAboveDb); v ("curve", curve);
        v ("lookaheadSec", lookaheadSec); v ("attackSec", attackSec); v ("releaseFastSec", releaseFastSec);
        v ("releaseSlowSec", releaseSlowSec); v ("sustainSec", sustainSec); v ("gainSmoothSec", gainSmoothSec);
        v ("switchFadeSec", switchFadeSec);
    }
};

/** Low-level lift (upward compression) as a level-dependent gain >= 1 on the delayed signal.
    Latency is fixed (the look-ahead), on or off. Off: a pure delay. Never boosts above `amountDb`. */
class Lift
{
public:
    void prepare (double sampleRate, int numChannels, int maxBlockSize, const LiftTuning& tuning);
    void reset();
    int latency() const noexcept;
    void setParams (bool on, float amountDb) noexcept;
    void process (float* const* io, int numSamples) noexcept;
    /** Steady-state gain in dB for a detector level in dB re ceiling (for tests and fitting). */
    static float staticGainDb (float levelDb, float amountDb, const LiftTuning& tuning) noexcept;
    /** Largest boost (dB) applied in the last process() call. */
    float lastBoostDb() const noexcept;

private:
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
    float lastBoost_ = 0;
};

} // namespace lufsmaxx
