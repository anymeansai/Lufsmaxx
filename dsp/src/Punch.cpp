// Punch: transient lift after the limiter. A short, bounded boost on attacks, one gain for all channels,
// applied to the delayed signal, and only where that signal is near the ceiling. The engine runs it
// between MultibandStage and CatchLimiter: material the limiter brought to the ceiling gets its attacks
// lifted and the catch limiter takes the peaks back, which leaves dense material louder; material well
// below the ceiling (nothing was limited) passes untouched.
//
// Per sample:
//   1. Detector. The largest |x| across channels, on the undelayed input, feeds a fast and a slow
//      one-pole follower. On an attack the fast one runs ahead; their ratio in dB, taken from
//      sensitivityDb over a span of rangeDb, is the transient strength 0..1.
//   2. Gate. The same largest |x|, held over the last 2*LA+1 samples (the window the smoothing spans),
//      in dB re the ceiling: from gateStartDb over a span of gateRangeDb it opens from 0 to 1.
//   3. Raw boost. Strength x gate x amount x maxBoostDb, in dB. Zero while the stage is off.
//   4. Hold. The largest raw boost of the last holdSec. The detector lets go within a few fast time
//      constants; the hold decides how much of the attack is lifted.
//   5. Smoothing. A Hann-weighted mean over 2*LA+1 samples turns the held steps into ramps, so the
//      gain has no corners. The audio is 2*LA late: the ramp is complete when the attack arrives.
//   6. Gain. The delayed samples are multiplied by 10^(boost/20) >= 1, or copied when the boost is zero.
//
// The followers and the gate's level never stop, also while the stage is off, so switching on behaves
// as if the detector had been listening all along. On/off and amount changes need no ramp of their
// own: they change the raw boost, which reaches the audio through the same hold and smoothing as
// everything else.

#include "lufsmaxx/Punch.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace lufsmaxx {

namespace {

// Range of the Amount parameter (Settings::punch).
constexpr float kMaxAmount = 2.0f;

// Added to both followers before the ratio is taken (-180 dB). Digital silence then reads as "no
// difference" instead of 0/0, and material far below any real noise floor cannot fake a transient.
constexpr double kDetectorFloor = 1e-9;

// Follower states this small are inaudible by hundreds of dB. Setting them to zero keeps the
// recursions out of the denormal range and makes silence end in exactly the state reset() gives.
constexpr double kFlushBelow = 1e-30;

// An infinite sample must not get into the followers: they could never come back from it.
constexpr float kLargestLevel = std::numeric_limits<float>::max();

/** Not-a-number counts as no punch. */
float limitAmount (float amount) noexcept
{
    return amount > 0.0f ? std::min (amount, kMaxAmount) : 0.0f;
}

int secondsToSamples (float seconds, double sampleRate) noexcept
{
    return seconds > 0.0f ? roundToInt (static_cast<double> (seconds) * sampleRate) : 0;
}

double dbToRatio (double db) noexcept { return std::pow (10.0, db / 20.0); }

} // namespace

//======================================================================================================

void Punch::prepare (double sampleRate, int numChannels, int /*maxBlockSize*/, const PunchTuning& tuning)
{
    // process() works sample by sample and keeps no per-block buffers, so the block size sizes nothing.
    numCh_ = std::clamp (numChannels, 0, kMaxChannels);

    const int lookahead = secondsToSamples (tuning.lookaheadSec, sampleRate);
    latency_ = 2 * lookahead;

    for (int ch = 0; ch < kMaxChannels; ++ch)
        delay_[ch].prepare (ch < numCh_ ? latency_ : 0);

    // The gate's level spans the smoothing window; the hold covers the current sample and the hold time
    // behind it.
    level_.prepare (latency_ + 1);
    hold_.prepare (secondsToSamples (tuning.holdSec, sampleRate) + 1);
    smooth_.prepare (latency_ + 1);

    fastCoeff_ = onePoleCoeff (tuning.fastSec, sampleRate);
    slowCoeff_ = onePoleCoeff (tuning.slowSec, sampleRate);

    // A negative maximum would turn the boost into a cut, which the hold (a maximum) cannot carry.
    maxBoostDb_ = tuning.maxBoostDb > 0.0f ? tuning.maxBoostDb : 0.0f;

    // A range that is not positive makes the strength a switch at sensitivityDb.
    const double range = tuning.rangeDb > 0.0f ? static_cast<double> (tuning.rangeDb) : 0.0;
    sensitivityDb_ = tuning.sensitivityDb;
    strengthPerDb_ = range > 0.0 ? 1.0 / range : 0.0;
    startRatio_ = dbToRatio (sensitivityDb_);
    fullRatio_ = dbToRatio (sensitivityDb_ + range);

    // The gate the same way: a range that is not positive makes it a switch at gateStartDb.
    const double gateRange = tuning.gateRangeDb > 0.0f ? static_cast<double> (tuning.gateRangeDb) : 0.0;
    gateStartDb_ = tuning.gateStartDb;
    gatePerDb_ = gateRange > 0.0 ? 1.0 / gateRange : 0.0;
    gateStartLevel_ = dbToRatio (gateStartDb_);
    gateFullLevel_ = dbToRatio (gateStartDb_ + gateRange);

    reset();
}

void Punch::reset()
{
    for (auto& d : delay_)
        d.reset();

    level_.reset();
    hold_.reset();
    smooth_.reset();

    // Where endless silence leaves the detector.
    fast_ = 0.0;
    slow_ = 0.0;

    boostDb_ = 0.0f;
    gain_ = 1.0f;
}

int Punch::latency() const noexcept { return latency_; }

void Punch::setParams (bool on, float amount) noexcept
{
    on_ = on;
    amount_ = limitAmount (amount);
}

//======================================================================================================

void Punch::process (float* const* io, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;

    const int numCh = numCh_;
    const double fastCoeff = fastCoeff_;
    const double slowCoeff = slowCoeff_;
    const double sensitivityDb = sensitivityDb_;
    const double strengthPerDb = strengthPerDb_;
    const double startRatio = startRatio_;
    const double fullRatio = fullRatio_;
    const double gateStartDb = gateStartDb_;
    const double gatePerDb = gatePerDb_;
    const double gateStartLevel = gateStartLevel_;
    const double gateFullLevel = gateFullLevel_;

    // Boost in dB for a full transient with the settings of this block.
    const float fullBoostDb = on_ ? amount_ * maxBoostDb_ : 0.0f;

    // The smoothed boost is a weighted mean of raw boosts, none of which exceeds this. The limit only
    // stops rounding in the mean from carrying the gain past the documented maximum.
    const float boostCeilingDb = kMaxAmount * maxBoostDb_;

    // Locals for the block: the compiler cannot keep members in registers across the writes to io.
    double fast = fast_;
    double slow = slow_;
    float boostDb = boostDb_;
    float gain = gain_;

    for (int i = 0; i < numSamples; ++i)
    {
        // --- Detector ----------------------------------------------------------------------------
        float peak = 0.0f;

        for (int ch = 0; ch < numCh; ++ch)
        {
            const float magnitude = std::abs (io[ch][i]);

            if (magnitude > peak)   // false for a NaN sample, which therefore never reaches the state
                peak = magnitude;
        }

        const float level = std::min (peak, kLargestLevel);

        fast += fastCoeff * (static_cast<double> (level) - fast);
        slow += slowCoeff * (static_cast<double> (level) - slow);

        if (fast < kFlushBelow) fast = 0.0;
        if (slow < kFlushBelow) slow = 0.0;

        // The gate's level: the peak over the window the smoothing will spread this sample's boost over.
        const double held = level_.push (level);

        // --- Raw boost -----------------------------------------------------------------------------
        float raw = 0.0f;

        // Material at or below the gate's start was not limited: no boost, whatever the detector says.
        if (fullBoostDb > 0.0f && held > gateStartLevel)
        {
            const double quick = fast + kDetectorFloor;
            const double steady = slow + kDetectorFloor;

            // Steady material sits below the start ratio and a clear attack above the full ratio, so
            // the logarithm is only needed for the samples in between. The same holds for the gate.
            double strength = 0.0;

            if (quick >= steady * fullRatio)
                strength = 1.0;
            else if (quick > steady * startRatio)
                strength = std::clamp ((20.0 * std::log10 (quick / steady) - sensitivityDb) * strengthPerDb, 0.0, 1.0);

            if (strength > 0.0)
            {
                const double gate = held >= gateFullLevel
                                      ? 1.0
                                      : std::clamp ((20.0 * std::log10 (held) - gateStartDb) * gatePerDb, 0.0, 1.0);

                raw = static_cast<float> (static_cast<double> (fullBoostDb) * strength * gate);
            }
        }

        // --- Hold and smoothing ----------------------------------------------------------------------
        const float boost = std::min (smooth_.push (hold_.push (raw)), boostCeilingDb);

        // --- Gain on the delayed signal ----------------------------------------------------------------
        if (boost > 0.0f)
        {
            if (boost != boostDb)
            {
                boostDb = boost;
                gain = dbToLin (boost);
            }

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

    fast_ = fast;
    slow_ = slow;
    boostDb_ = boostDb;
    gain_ = gain;
}

//======================================================================================================
// PunchDrive: the boost MultibandStage applies to its bands before limiting them (see Punch.h).
//
// The overshoot o (dB over the ceiling) of the linked band sum is held for driveHoldSec: h. A memory m
// follows h, rising with driveRiseSec and falling with driveReleaseSec. |h - m| is the size of the last
// change in the limiting: at an attack h runs ahead of m, when the limiting eases m stays behind and
// fades. Steady limiting (also of a tone whose peaks come faster than the hold) and no limiting at all
// give zero. The raw boost, amount x min (driveMaxDb, |h - m|), is Hann-smoothed over
// 2 L + 1 samples, which makes the output L late; the stage delays its bands by L, so the boost is
// centred on the event and begins L before it.

void PunchDrive::prepare (double sampleRate, const PunchTuning& tuning)
{
    // Not-a-number and negative maxima count as no drive.
    active_ = tuning.driveMaxDb > 0.0f;
    maxBoostDb_ = active_ ? tuning.driveMaxDb : 0.0f;
    lookahead_ = active_ ? secondsToSamples (tuning.driveLookaheadSec, sampleRate) : 0;

    hold_.prepare (active_ ? secondsToSamples (tuning.driveHoldSec, sampleRate) + 1 : 1);
    smooth_.prepare (2 * lookahead_ + 1);

    riseCoeff_ = onePoleCoeff (tuning.driveRiseSec, sampleRate);
    fallCoeff_ = onePoleCoeff (tuning.driveReleaseSec, sampleRate);

    reset();
}

void PunchDrive::reset()
{
    hold_.reset();
    smooth_.reset();
    memory_ = 0.0;
}

void PunchDrive::setParams (bool on, float amount) noexcept
{
    on_ = on;
    amount_ = limitAmount (amount);
}

void PunchDrive::process (const float* level, float* boostDb, int numSamples) noexcept
{
    if (! active_)
    {
        std::fill_n (boostDb, std::max (0, numSamples), 0.0f);
        return;
    }

    const double rise = riseCoeff_;
    const double fall = fallCoeff_;
    const double limit = maxBoostDb_;
    // The amount reaches the audio through the smoothing like every other change, so on/off and
    // amount changes need no ramp of their own. As in Punch, the state runs on while the stage is off.
    const double amount = on_ ? static_cast<double> (amount_) : 0.0;
    const float boostCeilingDb = kMaxAmount * maxBoostDb_;
    double memory = memory_;

    for (int i = 0; i < numSamples; ++i)
    {
        // Not-a-number fails the test and counts as no overshoot; infinity is held at the largest float.
        const float v = level[i];
        const float overshoot = v > 1.0f ? 20.0f * std::log10 (std::min (v, kLargestLevel)) : 0.0f;
        const double held = static_cast<double> (hold_.push (overshoot));

        memory += (held > memory ? rise : fall) * (held - memory);
        if (memory < kFlushBelow)
            memory = 0.0;

        const double raw = amount * std::min (limit, std::abs (held - memory));
        boostDb[i] = std::clamp (smooth_.push (static_cast<float> (raw)), 0.0f, boostCeilingDb);
    }

    memory_ = memory;
}

} // namespace lufsmaxx
