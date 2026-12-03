// Low-level lift: upward compression as one gain >= 1 for all channels, applied to the delayed signal.
//
// Per sample:
//   1. Detector. The largest |x| across channels, on the undelayed input, held for as long as a
//      sample stays in the delay. The gain therefore knows about a peak from the moment it enters
//      the delay until it has left, and has the whole look-ahead to get out of its way.
//   2. Static curve. The held level picks a share of the amount: all of it for quiet material, none
//      near the ceiling, a cosine taper in between.
//   3. Dynamics. Two followers chase that target, both down with a fast attack. The main one comes
//      back up with a release that is quick after a short peak and slow after a sustained loud
//      passage; the quick one always with releaseQuickSec. The applied share is their blend,
//      quickShare x quick + (1 - quickShare) x main.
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
    quickShare_ = tuning.quickShare > 0.0f ? std::min (static_cast<double> (tuning.quickShare), 1.0) : 0.0;
    mainShare_ = 1.0 - quickShare_;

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
    share_ = heldTaper_;
    shareQuick_ = heldTaper_;
    sustain_ = 1.0 - static_cast<double> (heldTaper_);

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
    return limitAmount (amountDb) * taperAt (level, tuning);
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
    const double amountCoeff = amountCoeff_;

    // Locals for the block: the compiler cannot keep members in registers across the writes to io.
    int fadePos = fadePos_;
    double fade = static_cast<double> (fadePos) / fadeLength;
    double amount = amount_;
    double share = share_;
    double shareQuick = shareQuick_;
    double sustain = sustain_;
    float heldPeak = heldPeak_;
    float heldTaper = heldTaper_;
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
            heldTaper = taperAt (levelOfPeak (held), tuning_);
        }

        const double target = heldTaper;

        // --- Dynamics --------------------------------------------------------------------------
        // The sustain measure rises while the level keeps the lift away and falls back while the
        // lift is allowed, so it remembers for how long the programme has been loud.
        sustain += sustainCoeff * ((1.0 - target) - sustain);

        if (sustain < kFlushBelow)
            sustain = 0.0;

        // Less lift wanted: the level rose, get out of the way quickly.
        // More lift wanted: come back at a speed that depends on what came before.
        const double coeff = target < share ? attackCoeff : releaseFastCoeff + sustain * releaseRange;
        share += coeff * (target - share);

        if (share < kFlushBelow)
            share = 0.0;

        // The quick part: the same attack, a release that ignores the history.
        shareQuick += (target < shareQuick ? attackCoeff : releaseQuickCoeff) * (target - shareQuick);

        if (shareQuick < kFlushBelow)
            shareQuick = 0.0;

        // With quickShare 0 this is 0 x quick + 1 x main: exactly the main share, as before the split.
        const double applied = quickShare * shareQuick + mainShare * share;

        // --- Gain on the delayed signal ----------------------------------------------------------
        const double boost = effectiveAmount * applied;

        if (boost >= kFlushBelow)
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
    heldPeak_ = heldPeak;
    heldTaper_ = heldTaper;
    boostDb_ = boostDb;
    gain_ = gain;
    lastBoost_ = maxBoost;
}

} // namespace lufsmaxx
