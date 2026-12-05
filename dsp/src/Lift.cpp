// Low-level lift: upward compression as one gain for all channels, applied to the delayed signal.
// The gain is >= 1, except that with cutShare > 0 loud material is also cut.
//
// Per sample:
//   1. Detector. The largest |x| across channels, on the undelayed input, held for as long as a
//      sample stays in the delay. The gain therefore knows about a peak from the moment it enters
//      the delay until it has left, and has the whole look-ahead to get out of its way.
//   2. Static curve. The held level picks a share of the amount: all of it for quiet material, none
//      near the ceiling, a cosine taper in between; above noneAboveDb a negative share that grows
//      to -cutShare over cutRangeDb (the same cosine shape).
//   3. Dynamics. Two followers chase that target, both down with a fast attack. The main one comes
//      back up with a release that is quick after a short peak and slow after a sustained loud
//      passage; the quick one always with releaseQuickSec. The applied share is their blend,
//      quickShare x quick + (1 - quickShare) x main. A negative applied share is eased by
//      1 - cutEase x ease, where ease follows the cut part of the held level with cutEaseSec.
//   4. Gain. Boost in dB = effective amount x applied share, where the effective amount is the
//      smoothed Amount times the on/off ramp.
//
// The detector and the dynamics never stop, also while the stage is off. Switching on then behaves
// as if the lift had been following the programme all along, and there is one code path for the state.

#include "lufsmaxx/Lift.h"

#include <algorithm>
#include <cmath>

namespace lufsmaxx {

namespace {

// Range of the Amount parameter (Settings::liftDb).
constexpr float kMaxAmountDb = 10.0f;

// The detector reports nothing below this, so that digital silence has a level like any other
// very quiet signal. It only matters to a tuning whose lower level lies below it.
constexpr float kLevelFloorDb = -120.0f;

// Smoother states this small are inaudible by hundreds of dB. Setting them to zero keeps the
// recursions out of the denormal range and lets "no boost" be exactly no boost.
constexpr double kFlushBelow = 1e-30;

/** Not-a-number counts as no lift. */
float limitAmount (float amountDb) noexcept
{
    return amountDb > 0.0f ? std::min (amountDb, kMaxAmountDb) : 0.0f;
}

float levelOfPeak (float peak) noexcept
{
    return std::max (kLevelFloorDb, linToDb (peak));
}

/** Share of the amount that a steady level gets: 1 up to the lower level, 0 from the upper level on,
    and a half cosine in between, so the curve leaves both ends without a corner. */
float taperAt (float levelDb, const LiftTuning& t) noexcept
{
    if (levelDb <= t.fullBelowDb)
        return 1.0f;

    if (! (levelDb < t.noneAboveDb))    // also catches a level that is not a number
        return 0.0f;

    // Only reached with fullBelowDb < levelDb < noneAboveDb, so the span is positive and u is in (0, 1).
    const float u = (levelDb - t.fullBelowDb) / (t.noneAboveDb - t.fullBelowDb);

    // The exponent bends the taper toward one end. Raising to the power 1 is exact, so skipping it
    // gives the same value; an exponent that is not positive has no meaning here and is read as 1.
    const float bent = (t.curve > 0.0f && t.curve != 1.0f) ? std::pow (u, t.curve) : u;

    return 0.5f + 0.5f * std::cos (kPi * bent);
}

/** Cut part of the static curve (0..1): 0 up to noneAboveDb, 1 from noneAboveDb + cutRangeDb on, a half
    cosine in between (so the whole curve leaves noneAboveDb without a corner). A range that is not
    positive makes it a step. */
float cutAt (float levelDb, const LiftTuning& t) noexcept
{
    if (! (levelDb > t.noneAboveDb))
        return 0.0f;

    const float range = t.cutRangeDb;

    if (! (range > 0.0f) || ! (levelDb < t.noneAboveDb + range))
        return 1.0f;

    return 0.5f - 0.5f * std::cos (kPi * ((levelDb - t.noneAboveDb) / range));
}

/** 0..1, not-a-number counts as 0. */
double limitShare (float share) noexcept
{
    return share > 0.0f ? std::min (static_cast<double> (share), 1.0) : 0.0;
}

int secondsToSamples (float seconds, double sampleRate) noexcept
{
    return seconds > 0.0f ? roundToInt (static_cast<double> (seconds) * sampleRate) : 0;
}

} // namespace

//======================================================================================================

void Lift::prepare (double sampleRate, int numChannels, int /*maxBlockSize*/, const LiftTuning& tuning)
{
    // process() works sample by sample and keeps no per-block buffers, so the block size sizes nothing.
    tuning_ = tuning;
    numCh_ = std::clamp (numChannels, 0, kMaxChannels);
    latency_ = secondsToSamples (tuning.lookaheadSec, sampleRate);

    for (int ch = 0; ch < kMaxChannels; ++ch)
        delay_[ch].prepare (ch < numCh_ ? latency_ : 0);

    // The window covers the sample that is leaving the delay and everything behind it.
    hold_.prepare (latency_ + 1);

    attackCoeff_ = onePoleCoeff (tuning.attackSec, sampleRate);
    releaseFastCoeff_ = onePoleCoeff (tuning.releaseFastSec, sampleRate);
    releaseSlowCoeff_ = onePoleCoeff (tuning.releaseSlowSec, sampleRate);
    releaseQuickCoeff_ = onePoleCoeff (tuning.releaseQuickSec, sampleRate);
    sustainCoeff_ = onePoleCoeff (tuning.sustainSec, sampleRate);
    amountCoeff_ = onePoleCoeff (tuning.gainSmoothSec, sampleRate);

    // A blend of two shares in 0..1 stays in 0..1, which keeps the boost within the amount.
    // Not-a-number counts as 0.
    quickShare_ = limitShare (tuning.quickShare);
    mainShare_ = 1.0 - quickShare_;

    // The cut is a share of the amount like the boost, so it scales with Amount and the on/off ramp.
    cutShare_ = limitShare (tuning.cutShare);
    cutEase_ = limitShare (tuning.cutEase);
    easeCoeff_ = onePoleCoeff (tuning.cutEaseSec, sampleRate);

    // A ramp of less than one sample is a switch on the next sample.
    fadeLength_ = std::max (1, secondsToSamples (tuning.switchFadeSec, sampleRate));

    reset();
}

void Lift::reset()
{
    for (auto& d : delay_)
        d.reset();

    hold_.reset();

    // Start where endless silence would have left the detector and the dynamics.
    heldPeak_ = 0.0f;
    heldTaper_ = taperAt (levelOfPeak (heldPeak_), tuning_);
    heldCut_ = cutAt (levelOfPeak (heldPeak_), tuning_);
    heldTarget_ = static_cast<double> (heldTaper_) - cutShare_ * static_cast<double> (heldCut_);
    share_ = heldTarget_;
    shareQuick_ = heldTarget_;
    sustain_ = 1.0 - static_cast<double> (heldTaper_);
    ease_ = heldCut_;

    boostDb_ = 0.0f;
    gain_ = 1.0f;
    lastBoost_ = 0.0f;

    // The amount and the on/off ramp are taken from the settings when the first sample arrives.
    primed_ = false;
    amount_ = 0.0;
    fadePos_ = 0;
}

int Lift::latency() const noexcept { return latency_; }

void Lift::setParams (bool on, float amountDb) noexcept
{
    on_ = on;
    amountTarget_ = limitAmount (amountDb);
}

float Lift::staticGainDb (float levelDb, float amountDb, const LiftTuning& tuning) noexcept
{
    // Same limits as the processor, so this is what process() settles to for any arguments.
    // (Written so that a level that is not a number reaches taperAt() as it is.)
    const float level = levelDb < kLevelFloorDb ? kLevelFloorDb : levelDb;
    const float cutShare = static_cast<float> (limitShare (tuning.cutShare));
    const float cut = cutShare > 0.0f ? cutAt (level, tuning) : 0.0f;

    // With cutShare 0 this is the taper itself, as before the cut existed.
    const float target = taperAt (level, tuning) - cutShare * cut;

    // A steady level leaves the ease measure at the cut part itself.
    const float applied = target < 0.0f ? target * (1.0f - static_cast<float> (limitShare (tuning.cutEase)) * cut) : target;

    return limitAmount (amountDb) * applied;
}

float Lift::lastBoostDb() const noexcept { return lastBoost_; }

//======================================================================================================

void Lift::process (float* const* io, int numSamples) noexcept
{
    lastBoost_ = 0.0f;

    if (numSamples <= 0)
        return;

    if (! primed_)
    {
        amount_ = amountTarget_;
        fadePos_ = on_ ? fadeLength_ : 0;
        primed_ = true;
    }

    const int numCh = numCh_;
    const double amountTarget = amountTarget_;
    const int fadeGoal = on_ ? fadeLength_ : 0;
    const double fadeLength = fadeLength_;
    const double attackCoeff = attackCoeff_;
    const double releaseFastCoeff = releaseFastCoeff_;
    const double releaseRange = releaseSlowCoeff_ - releaseFastCoeff_;
    const double releaseQuickCoeff = releaseQuickCoeff_;
    const double quickShare = quickShare_;
    const double mainShare = mainShare_;
    const double sustainCoeff = sustainCoeff_;
    const double cutShare = cutShare_;
    const double cutEase = cutEase_;
    const double easeCoeff = easeCoeff_;
    const double amountCoeff = amountCoeff_;

    // Locals for the block: the compiler cannot keep members in registers across the writes to io.
    int fadePos = fadePos_;
    double fade = static_cast<double> (fadePos) / fadeLength;
    double amount = amount_;
    double share = share_;
    double shareQuick = shareQuick_;
    double sustain = sustain_;
    double ease = ease_;
    float heldPeak = heldPeak_;
    float heldTaper = heldTaper_;
    float heldCut = heldCut_;
    double heldTarget = heldTarget_;
    float boostDb = boostDb_;
    float gain = gain_;
    float maxBoost = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        // --- What the user asked for -----------------------------------------------------------
        if (amount != amountTarget)
        {
            amount += amountCoeff * (amountTarget - amount);

            if (std::abs (amountTarget - amount) < kFlushBelow)
                amount = amountTarget;
        }

        if (fadePos != fadeGoal)
        {
            // Counting whole steps makes both ends exact: 0 / N is 0 and N / N is 1.
            fadePos += fadePos < fadeGoal ? 1 : -1;
            fade = static_cast<double> (fadePos) / fadeLength;
        }

        const double effectiveAmount = amount * fade;

        // --- Detector --------------------------------------------------------------------------
        float peak = 0.0f;

        for (int ch = 0; ch < numCh; ++ch)
        {
            const float magnitude = std::abs (io[ch][i]);

            if (magnitude > peak)   // false for a NaN sample, which therefore never reaches the state
                peak = magnitude;
        }

        const float held = hold_.push (peak);

        if (held != heldPeak)
        {
            heldPeak = held;
            const float level = levelOfPeak (held);
            heldTaper = taperAt (level, tuning_);
            heldCut = cutAt (level, tuning_);
            // With cutShare 0 this is the taper itself: x - 0 x c is exactly x.
            heldTarget = static_cast<double> (heldTaper) - cutShare * static_cast<double> (heldCut);
        }

        const double target = heldTarget;

        // --- Dynamics --------------------------------------------------------------------------
        // The sustain measure rises while the level keeps the lift away and falls back while the
        // lift is allowed, so it remembers for how long the programme has been loud. It reads the
        // taper alone, so it stays within 0..1 when the target goes below 0.
        sustain += sustainCoeff * ((1.0 - static_cast<double> (heldTaper)) - sustain);

        if (sustain < kFlushBelow)
            sustain = 0.0;

        // The ease measure: how long the level has been in the cut range, forgotten as fast.
        ease += easeCoeff * (static_cast<double> (heldCut) - ease);

        if (ease < kFlushBelow)
            ease = 0.0;

        // Less lift wanted: the level rose, get out of the way quickly.
        // More lift wanted: come back at a speed that depends on what came before.
        const double coeff = target < share ? attackCoeff : releaseFastCoeff + sustain * releaseRange;
        share += coeff * (target - share);

        // (A share that never goes below 0 is flushed exactly as before the cut existed.)
        if (std::abs (share) < kFlushBelow)
            share = 0.0;

        // The quick part: the same attack, a release that ignores the history.
        shareQuick += (target < shareQuick ? attackCoeff : releaseQuickCoeff) * (target - shareQuick);

        if (std::abs (shareQuick) < kFlushBelow)
            shareQuick = 0.0;

        // With quickShare 0 this is 0 x quick + 1 x main: exactly the main share, as before the split.
        double applied = quickShare * shareQuick + mainShare * share;

        // A cut gives part of itself back while the level stays loud (never reached with cutShare 0).
        if (applied < 0.0)
            applied *= 1.0 - cutEase * ease;

        // --- Gain on the delayed signal ----------------------------------------------------------
        const double boost = effectiveAmount * applied;

        if (std::abs (boost) >= kFlushBelow)
        {
            const float db = static_cast<float> (boost);

            if (db != boostDb)
            {
                boostDb = db;
                gain = dbToLin (db);
            }

            if (db > maxBoost)
                maxBoost = db;

            for (int ch = 0; ch < numCh; ++ch)
                io[ch][i] = delay_[ch].push (io[ch][i]) * gain;
        }
        else
        {
            // No boost: hand the delayed samples on untouched instead of multiplying by a computed one.
            for (int ch = 0; ch < numCh; ++ch)
                io[ch][i] = delay_[ch].push (io[ch][i]);
        }
    }

    fadePos_ = fadePos;
    amount_ = amount;
    share_ = share;
    shareQuick_ = shareQuick;
    sustain_ = sustain;
    ease_ = ease;
    heldPeak_ = heldPeak;
    heldTaper_ = heldTaper;
    heldCut_ = heldCut;
    heldTarget_ = heldTarget;
    boostDb_ = boostDb;
    gain_ = gain;
    lastBoost_ = maxBoost;
}

} // namespace lufsmaxx
