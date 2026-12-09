#pragma once

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/DelayLine.h"
#include "lufsmaxx/util/Math.h"
#include "lufsmaxx/util/SlidingMax.h"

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
    float quickShare = 0.0f;        ///< part of the lift (0..1) that returns with releaseQuickSec (0 = one release state)
    float releaseQuickSec = 0.02f;  ///< return of the quick part, whatever came before
    float cutShare = 0.0f;          ///< deepest cut for loud material, as a share (0..1) of the amount (0 = the lift only boosts)
    float cutRangeDb = 6.0f;        ///< the cut grows from 0 at noneAboveDb to cutShare at noneAboveDb + cutRangeDb
    float cutEase = 0.0f;           ///< part of the cut (0..1) given back while the level stays loud, and taken again after it
    float cutEaseSec = 0.03f;       ///< time constant of that easing, both ways

    template <class V> void visit (V&& v)
    {
        v ("fullBelowDb", fullBelowDb); v ("noneAboveDb", noneAboveDb); v ("curve", curve);
        v ("lookaheadSec", lookaheadSec); v ("attackSec", attackSec); v ("releaseFastSec", releaseFastSec);
        v ("releaseSlowSec", releaseSlowSec); v ("sustainSec", sustainSec); v ("gainSmoothSec", gainSmoothSec);
        v ("switchFadeSec", switchFadeSec); v ("quickShare", quickShare); v ("releaseQuickSec", releaseQuickSec);
        v ("cutShare", cutShare); v ("cutRangeDb", cutRangeDb); v ("cutEase", cutEase); v ("cutEaseSec", cutEaseSec);
    }
};

/** Low-level lift (upward compression) as a level-dependent gain on the delayed signal: a boost for quiet
    material and, with cutShare > 0, a cut around loud material. Latency is fixed (the look-ahead), on or
    off. Off: a pure delay. Never boosts above `amountDb`, never cuts more than cutShare x `amountDb`.
    With cutShare 0 (the default) the gain is always >= 1. */
class Lift
{
public:
    void prepare (double sampleRate, int numChannels, int maxBlockSize, const LiftTuning& tuning);
    void reset();
    int latency() const noexcept;
    void setParams (bool on, float amountDb) noexcept;
    void process (float* const* io, int numSamples) noexcept;
    /** Steady-state gain in dB for a detector level in dB re ceiling (for tests and fitting). Negative
        where the level is loud enough to be cut (the eased cut, as a steady level leaves it). */
    static float staticGainDb (float levelDb, float amountDb, const LiftTuning& tuning) noexcept;
    /** Largest boost (dB) applied in the last process() call; 0 when every sample was cut or left alone. */
    float lastBoostDb() const noexcept;

private:
    // How the pieces fit together (the details are in Lift.cpp):
    //
    //   boost in dB = effective amount x share
    //
    // The share (-cutShare..1) is the part that follows the programme: it chases the static target of
    // the held peak level with the attack and a release. The target is the taper (1 for quiet material,
    // 0 near the ceiling) minus the cut (0 up to noneAboveDb, cutShare from noneAboveDb + cutRangeDb on).
    // Two followers chase the same target with the same attack: the main one releases at a speed that
    // depends on what came before, the quick one always at releaseQuickSec. The share is their blend,
    // quickShare x quick + (1 - quickShare) x main, so the lift can come back in two stages: the quick
    // part within a few tens of ms, the rest after the programme. With quickShare 0 the share is the
    // main follower alone.
    //
    // A negative share (a cut) is eased while the level stays in the cut range: the ease measure follows
    // the cut part of the held level with cutEaseSec, and the cut is scaled by 1 - cutEase x ease. The
    // cut is therefore deepest at the onset of loud material, gives part of itself back while it lasts,
    // and takes it again when the level drops, before the release brings the boost back.
    //
    // The effective amount is the part that follows the user: the smoothed Amount times the on/off
    // ramp. Keeping the two apart means that the boost can never exceed the amount (nor the cut
    // cutShare x amount), and that it is exactly zero the moment the stage has faded out, so "off" can
    // be a plain copy without a step in the gain.

    // --- Fixed by prepare() ---
    LiftTuning tuning_;
    int numCh_ = 0;
    int latency_ = 0;               ///< the look-ahead in samples
    int fadeLength_ = 1;            ///< samples an on/off ramp takes
    double attackCoeff_ = 1.0;      ///< one-pole coefficients, as in y += a * (x - y)
    double releaseFastCoeff_ = 1.0;
    double releaseSlowCoeff_ = 1.0;
    double releaseQuickCoeff_ = 1.0;
    double sustainCoeff_ = 1.0;
    double quickShare_ = 0.0;       ///< tuning.quickShare limited to 0..1
    double mainShare_ = 1.0;        ///< 1 - quickShare_
    double cutShare_ = 0.0;         ///< tuning.cutShare limited to 0..1
    double cutEase_ = 0.0;          ///< tuning.cutEase limited to 0..1
    double easeCoeff_ = 1.0;
    double amountCoeff_ = 1.0;

    // --- Set by the user ---
    bool on_ = false;
    float amountTarget_ = 0.0f;     ///< dB, already limited to the parameter range

    // --- Running state ---
    DelayLine delay_[kMaxChannels]; ///< the audio, late by the look-ahead
    SlidingMax hold_;               ///< linked peak, held for as long as a sample stays in the delay

    /** False until the first sample after prepare() or reset(). That sample starts from the settings as
        they are, so a render that begins with the lift on does not fade it in. */
    bool primed_ = false;
    int fadePos_ = 0;               ///< on/off ramp: 0 = off .. fadeLength_ = on
    double amount_ = 0.0;           ///< smoothed amount in dB

    // Smoother states are double: in float a slow one-pole stops short of its target by a visible margin.
    double share_ = 1.0;            ///< main follower: release after the programme
    double shareQuick_ = 1.0;       ///< quick follower: release at releaseQuickSec
    double sustain_ = 0.0;          ///< 0 after short peaks .. 1 after sustained loud passages
    double ease_ = 0.0;             ///< 0 .. 1: how long the level has been in the cut range

    // The held peak and the boost both stay put for runs of samples, so the last result of each
    // transcendental is kept. A pure function of its key: it cannot change the output.
    float heldPeak_ = 0.0f;
    float heldTaper_ = 1.0f;        ///< static taper at heldPeak_
    float heldCut_ = 0.0f;          ///< cut part (0..1) at heldPeak_
    double heldTarget_ = 1.0;       ///< heldTaper_ - cutShare_ x heldCut_
    float boostDb_ = 0.0f;
    float gain_ = 1.0f;             ///< linear gain for boostDb_

    float lastBoost_ = 0.0f;
};

} // namespace lufsmaxx
