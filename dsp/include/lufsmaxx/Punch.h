#pragma once

#include <vector>

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/DelayLine.h"
#include "lufsmaxx/util/HannSmoother.h"
#include "lufsmaxx/util/Math.h"
#include "lufsmaxx/util/SlidingMax.h"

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
    float gateStartDb = -6.0f;      ///< held peak level (dB re the ceiling) at and below which there is no boost
    float gateRangeDb = 6.0f;       ///< level span above gateStartDb over which the boost reaches full

    template <class V> void visit (V&& v)
    {
        v ("maxBoostDb", maxBoostDb); v ("fastSec", fastSec); v ("slowSec", slowSec); v ("holdSec", holdSec);
        v ("lookaheadSec", lookaheadSec); v ("sensitivityDb", sensitivityDb); v ("rangeDb", rangeDb);
        v ("gateStartDb", gateStartDb); v ("gateRangeDb", gateRangeDb);
    }
};

/** Transient lift after the limiter: a short, bounded boost on attacks, linked across channels, only
    where the signal it receives is near the ceiling (that is, where limiting happens). The engine runs
    it between MultibandStage and CatchLimiter; the catch limiter takes the lifted peaks back to the
    ceiling, so dense limited material comes out louder and quiet material is left alone.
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
    // How the pieces fit together (the details are in Punch.cpp):
    //
    //   detector on the undelayed input -> raw boost in dB x level gate -> hold -> Hann smoothing
    //       -> gain on the delayed audio
    //
    // With LA = lookaheadSec in samples, the smoothing window is 2*LA+1 samples long and the audio is
    // delayed by 2*LA. A boost triggered by an attack has then finished its ramp when the attack leaves
    // the delay, and the ramp itself starts 2*LA earlier, on the material in front of the attack. The
    // delay is the latency, the same with the stage on or off. The gate reads the peak level over the
    // same 2*LA+1 samples the smoothing spans.

    // --- Fixed by prepare() ---
    int numCh_ = 0;
    int latency_ = 0;               ///< 2*LA: how late the audio is
    float maxBoostDb_ = 0.0f;       ///< boost at amount 1 for a full transient, never negative
    double fastCoeff_ = 1.0;        ///< one-pole coefficients, as in y += a * (x - y)
    double slowCoeff_ = 1.0;
    double sensitivityDb_ = 0.0;    ///< fast/slow difference where the boost starts
    double strengthPerDb_ = 0.0;    ///< 1 / rangeDb (0 for a range that is not positive)
    double startRatio_ = 1.0;       ///< sensitivityDb as a fast/slow ratio: at or below it there is no boost
    double fullRatio_ = 1.0;        ///< ratio at and above which the boost is full
    double gateStartDb_ = 0.0;      ///< held level (dB) at and below which the gate is shut
    double gatePerDb_ = 0.0;        ///< 1 / gateRangeDb (0 for a range that is not positive)
    double gateStartLevel_ = 1.0;   ///< gateStartDb as a linear level: at or below it no boost
    double gateFullLevel_ = 1.0;    ///< level at and above which the gate is fully open

    // --- Set by the user ---
    bool on_ = false;
    float amount_ = 0.0f;           ///< already limited to the parameter range

    // --- Running state ---
    DelayLine delay_[kMaxChannels]; ///< the audio, late by 2*LA
    SlidingMax level_;              ///< largest linked magnitude of the last 2*LA+1 input samples (the gate's level)
    SlidingMax hold_;               ///< keeps the raw boost up for holdSec after the detector lets go
    HannSmoother smooth_;           ///< turns the held steps into ramps of 2*LA samples
    double fast_ = 0.0;             ///< level followers of the linked magnitude
    double slow_ = 0.0;

    // While the boost is flat the gain does not change, so the last conversion from dB is kept.
    // A pure function of its key: it cannot change the output.
    float boostDb_ = 0.0f;
    float gain_ = 1.0f;             ///< linear gain for boostDb_
};

} // namespace lufsmaxx
