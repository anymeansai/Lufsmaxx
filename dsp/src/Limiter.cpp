// The engine (docs/DESIGN.md, "Limiter"). Per chunk of at most maxBlock samples:
//
//   in --+--> x gain --> DcBlocker --> Lift --> SoftClip --> MultibandStage --> Punch --> CatchLimiter = y --+
//        |              (faded in/out)                                                                   |
//        +--> dry delay (latency) -------------------------------------------------------------- dry --+
//
//   normal = y * output gain
//   delta  = y / gain - dry          (the gain the sample went in with, delayed with it)
//   out    = normal or delta, then crossfaded towards dry while Bypass is on
//
// Gain and Output are one-pole smoothed and start at their targets after a reset. Bypass, Delta and
// the DC filter fade linearly over bypassFadeSec. The DC blocker always runs and only its subtraction
// is faded, so switching it removes or restores the offset gradually instead of in one step. The stages keep running while bypassed, so switching back finds
// them exactly where uninterrupted processing would be. Every stage has a fixed latency, so the sum
// is fixed too, and the dry path and the delayed gain meet the processed signal sample for sample.
//
// Punch sits after the limiter: it lifts attacks only where the multiband stage left the signal near
// the ceiling (where limiting happened), and the catch limiter, which keeps the ceiling, takes the
// lifted peaks back. Dense limited material comes out louder; quiet material passes untouched.
// Its drive (tuning.multiband.punch.driveMaxDb > 0) acts inside the multiband stage instead, which
// gets the Punch switch and amount with its controls: see MultibandStage.cpp.

#include "lufsmaxx/Limiter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "lufsmaxx/Punch.h"
#include "lufsmaxx/Tuning.h"
#include "lufsmaxx/util/DelayLine.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

namespace {

// Numerical guard, not a tuning: the processed path takes input beyond this (120 dB over the
// ceiling) as this, and not-a-number as silence, so no stage ever sees a value it cannot hold.
// The dry path is left alone: Bypass is a bit-exact copy of whatever came in.
constexpr float kInputLimit = 1.0e6f;

float guarded (float v) noexcept
{
    if (v >= -kInputLimit && v <= kInputLimit)
        return v;

    return v > 0.0f ? kInputLimit : (v < 0.0f ? -kInputLimit : 0.0f);
}

/** Limits v to [lo, hi]; not-a-number gives lo. */
float limitTo (float v, float lo, float hi) noexcept
{
    return v >= lo ? (v <= hi ? v : hi) : lo;
}

// The documented ranges of the settings (Settings.h).
constexpr float kGainMaxDb = 20.0f;
constexpr float kOutputMinDb = -20.0f;
constexpr float kCharacterMax = 10.0f;
constexpr int kStyleMax = 3;
constexpr float kLiftMaxDb = 10.0f;
constexpr int kShapeMax = 2;
constexpr float kPunchMax = 2.0f;

Settings clampedSettings (const Settings& s) noexcept
{
    Settings c = s;
    c.gainDb = limitTo (s.gainDb, 0.0f, kGainMaxDb);
    c.outputDb = limitTo (s.outputDb, kOutputMinDb, 0.0f);
    c.character = limitTo (s.character, 0.0f, kCharacterMax);
    c.style = std::clamp (s.style, 0, kStyleMax);
    c.liftDb = limitTo (s.liftDb, 0.0f, kLiftMaxDb);
    c.softClipMix = limitTo (s.softClipMix, 0.0f, 1.0f);
    c.softClipShape = std::clamp (s.softClipShape, 0, kShapeMax);
    c.punch = limitTo (s.punch, 0.0f, kPunchMax);
    c.stereoIndTransient = limitTo (s.stereoIndTransient, 0.0f, 1.0f);
    c.stereoIndSustain = limitTo (s.stereoIndSustain, 0.0f, 1.0f);
    return c;
}

/** Moves a linear fade position one step toward on (fadeLength) or off (0). */
int stepFade (int pos, bool on, int fadeLength) noexcept
{
    return on ? std::min (pos + 1, fadeLength) : std::max (pos - 1, 0);
}

// Rows of the scratch buffer, each maxBlock long.
constexpr int kDryRows = kMaxChannels;              // [channel]: input, late by the latency
constexpr int kGainRow = kDryRows;                  // smoothed input gain, per sample
constexpr int kInverseRow = kGainRow + 1;           // 1 / gain, late by the latency
constexpr int kOutputRow = kInverseRow + 1;         // smoothed output gain
constexpr int kDeltaWeightRow = kOutputRow + 1;     // 0 normal .. 1 delta
constexpr int kBypassWeightRow = kDeltaWeightRow + 1;   // 0 processed .. 1 dry
constexpr int kDcWeightRow = kBypassWeightRow + 1;  // 0 DC kept .. 1 DC removed
constexpr int kNumRows = kDcWeightRow + 1;

} // namespace

struct Limiter::Impl
{
    Tuning tuning = fittedTuning();     ///< the fitted constants until setTuning() replaces them
    MeterFrame meters;

    DcBlocker dc;
    Lift lift;
    SoftClip softClip;
    MultibandStage multiband;
    Punch punch;                    ///< tuned by tuning.multiband.punch
    CatchLimiter catchLimiter;

    DelayLine dry[kMaxChannels];
    DelayLine inverseGain;          ///< 1 / gain, late by the latency, for Delta
    std::vector<float> scratch;     ///< kNumRows rows of maxBlock

    int numChannels = 0;
    int maxBlock = 0;               ///< 0 until prepare()
    int latency = 0;
    int fadeLength = 1;
    double smoothCoeff = 1.0;       ///< one-pole coefficient of the Gain and Output smoothers

    /** False until the first sample after prepare() or reset(): that sample takes the settings as
        they are, so nothing glides or fades in at the start of a render. */
    bool primed = false;
    double gain = 1.0;              ///< smoothed linear Gain (double: a float one-pole stops short)
    double output = 1.0;            ///< smoothed linear Output
    int deltaPos = 0;               ///< 0 .. fadeLength
    int bypassPos = 0;              ///< 0 .. fadeLength
    int dcPos = 0;                  ///< 0 .. fadeLength

    /** Meter values gathered over the chunks of one process() call. */
    struct Gathered
    {
        float inputPeak[kMaxChannels] = {};
        float outputPeak[kMaxChannels] = {};
        float dryPeak[kMaxChannels] = {};       ///< delayed input, before Gain
        float processedPeak[kMaxChannels] = {}; ///< processed signal divided by its Gain
        float bandGr[kNumBands] = {};
        float catchGr = 0;
        float lift = 0;
        double speedSum = 0;
    };

    void processChunk (float* const* io, int offset, int n, const Settings& s, Gathered& g) noexcept;
};

void Limiter::Impl::processChunk (float* const* io, int offset, int n, const Settings& s, Gathered& g) noexcept
{
    const int numCh = numChannels;
    const std::ptrdiff_t stride = maxBlock;
    float* const rows = scratch.data();
    float* const gainRow = rows + kGainRow * stride;
    float* const inverseRow = rows + kInverseRow * stride;
    float* const outputRow = rows + kOutputRow * stride;
    float* const deltaWeight = rows + kDeltaWeightRow * stride;
    float* const bypassWeight = rows + kBypassWeightRow * stride;
    float* const dcWeight = rows + kDcWeightRow * stride;

    float* audio[kMaxChannels] = {};
    for (int ch = 0; ch < numCh; ++ch)
        audio[ch] = io[ch] + offset;

    // ---- Per-sample controls, shared by the channels ----------------------------------------------
    const double gainTarget = static_cast<double> (dbToLin (s.gainDb));
    const double outputTarget = static_cast<double> (dbToLin (s.outputDb));
    const float fade = static_cast<float> (fadeLength);

    for (int i = 0; i < n; ++i)
    {
        gain += smoothCoeff * (gainTarget - gain);
        output += smoothCoeff * (outputTarget - output);
        gainRow[i] = static_cast<float> (gain);
        inverseRow[i] = 1.0f / gainRow[i];
        outputRow[i] = static_cast<float> (output);

        deltaPos = stepFade (deltaPos, s.delta, fadeLength);
        bypassPos = stepFade (bypassPos, s.bypass, fadeLength);
        dcPos = stepFade (dcPos, s.dcFilter, fadeLength);
        deltaWeight[i] = static_cast<float> (deltaPos) / fade;
        bypassWeight[i] = static_cast<float> (bypassPos) / fade;
        dcWeight[i] = static_cast<float> (dcPos) / fade;
    }

    // The inverse gain travels with the audio, so Delta divides each sample by the gain it went in
    // with. Its delay starts out as zeros, which meet the zeros the stages put out before their
    // latency has passed, so the start is silent rather than 0 / 0.
    inverseGain.process (inverseRow, inverseRow, n);

    // ---- Dry path, then Gain ------------------------------------------------------------------------
    for (int ch = 0; ch < numCh; ++ch)
    {
        float* const x = audio[ch];
        dry[ch].process (x, rows + ch * stride, n);

        float peak = g.inputPeak[ch];
        for (int i = 0; i < n; ++i)
        {
            const float v = guarded (x[i] * gainRow[i]);
            peak = std::max (peak, std::abs (v));
            x[i] = v;
        }

        g.inputPeak[ch] = peak;
    }

    // ---- The stages, in place -------------------------------------------------------------------------
    // The blocker tracks the offset even while it is off; the weight decides how much of it is taken
    // away. Settled off, the weight is exactly 0 and the audio passes bit for bit.
    dc.process (audio, n, dcWeight);

    lift.process (audio, n);
    softClip.process (audio, n);
    multiband.process (audio, n);
    punch.process (audio, n);
    catchLimiter.process (audio, n);

    for (int b = 0; b < kNumBands; ++b)
        g.bandGr[b] = std::max (g.bandGr[b], multiband.bandReductionDb (b));

    g.catchGr = std::max (g.catchGr, catchLimiter.lastReductionDb());
    g.lift = std::max (g.lift, lift.lastBoostDb());
    g.speedSum += static_cast<double> (multiband.speed()) * n;

    // ---- Output, Delta and Bypass -------------------------------------------------------------------
    for (int ch = 0; ch < numCh; ++ch)
    {
        float* const y = audio[ch];
        const float* const d = rows + ch * stride;
        float dryPeak = g.dryPeak[ch];
        float processedPeak = g.processedPeak[ch];
        float outPeak = g.outputPeak[ch];

        for (int i = 0; i < n; ++i)
        {
            const float processed = y[i] * inverseRow[i];   // back at the input's level
            const float normal = y[i] * outputRow[i];
            const float delta = processed - d[i];

            // The end points are taken as they are, so a settled state is exact.
            const float dw = deltaWeight[i];
            const float wet = dw <= 0.0f ? normal : (dw >= 1.0f ? delta : normal + dw * (delta - normal));
            const float bw = bypassWeight[i];
            const float out = bw <= 0.0f ? wet : (bw >= 1.0f ? d[i] : wet + bw * (d[i] - wet));

            dryPeak = std::max (dryPeak, std::abs (guarded (d[i])));     // the meter stays finite for any input
            processedPeak = std::max (processedPeak, std::abs (processed));
            outPeak = std::max (outPeak, std::abs (out));
            y[i] = out;
        }

        g.dryPeak[ch] = dryPeak;
        g.processedPeak[ch] = processedPeak;
        g.outputPeak[ch] = outPeak;
    }
}

//======================================================================================================

Limiter::Limiter() : impl_ (std::make_unique<Impl>()) {}
Limiter::~Limiter() = default;

void Limiter::setTuning (const Tuning& tuning) { impl_->tuning = tuning; }
const Tuning& Limiter::tuning() const noexcept { return impl_->tuning; }

void Limiter::prepare (double sampleRate, int numChannels, int maxBlockSize)
{
    Impl& m = *impl_;
    const Tuning& t = m.tuning;
    m.numChannels = std::clamp (numChannels, 1, kMaxChannels);
    m.maxBlock = std::max (1, maxBlockSize);

    m.dc.prepare (sampleRate, m.numChannels, t.dc);
    m.lift.prepare (sampleRate, m.numChannels, m.maxBlock, t.lift);
    m.softClip.prepare (sampleRate, m.numChannels, m.maxBlock, t.softClip);
    m.multiband.prepare (sampleRate, m.numChannels, m.maxBlock, t.multiband);
    m.punch.prepare (sampleRate, m.numChannels, m.maxBlock, t.multiband.punch);
    m.catchLimiter.prepare (sampleRate, m.numChannels, m.maxBlock, t.catchLimiter);

    // The DC blocker has no latency. None of these depends on a setting: Punch delays by its
    // look-ahead also while it is off.
    m.latency = m.lift.latency() + m.softClip.latency() + m.multiband.latency() + m.punch.latency()
              + m.catchLimiter.latency();

    for (int ch = 0; ch < kMaxChannels; ++ch)
        m.dry[ch].prepare (ch < m.numChannels ? m.latency : 0);

    m.inverseGain.prepare (m.latency);
    m.scratch.assign (static_cast<std::size_t> (kNumRows) * static_cast<std::size_t> (m.maxBlock), 0.0f);

    const double tau = static_cast<double> (t.gainSmoothSec);
    m.smoothCoeff = tau > 0.0 ? 1.0 - std::exp (-1.0 / (tau * sampleRate)) : 1.0;
    m.fadeLength = std::max (1, roundToInt (static_cast<double> (t.bypassFadeSec) * sampleRate));

    reset();
}

void Limiter::reset()
{
    Impl& m = *impl_;
    m.dc.reset();
    m.lift.reset();
    m.softClip.reset();
    m.multiband.reset();
    m.punch.reset();
    m.catchLimiter.reset();

    for (auto& d : m.dry)
        d.reset();

    m.inverseGain.reset();
    m.primed = false;
    m.meters = {};
}

int Limiter::latencySamples() const noexcept { return impl_->latency; }

void Limiter::process (float* const* io, int numSamples, const Settings& settings) noexcept
{
    Impl& m = *impl_;
    m.meters = {};

    // Not prepared: there is nowhere to keep a dry path, so the audio is left alone.
    if (m.maxBlock <= 0 || numSamples <= 0)
        return;

    const Settings s = clampedSettings (settings);

    if (! m.primed)
    {
        m.gain = static_cast<double> (dbToLin (s.gainDb));
        m.output = static_cast<double> (dbToLin (s.outputDb));
        m.deltaPos = s.delta ? m.fadeLength : 0;
        m.bypassPos = s.bypass ? m.fadeLength : 0;
        m.dcPos = s.dcFilter ? m.fadeLength : 0;
        m.primed = true;
    }

    m.lift.setParams (s.liftOn, s.liftDb);
    m.softClip.setParams (s.softClipOn, s.softClipMix, s.softClipShape);

    MultibandStage::Controls controls;
    controls.character = s.character;
    controls.style = s.style;
    controls.stereoIndTransient = s.stereoIndTransient;
    controls.stereoIndSustain = s.stereoIndSustain;
    controls.truePeak = s.truePeak;
    controls.punchOn = s.punchOn;       // for Punch's drive inside the band stage
    controls.punch = s.punch;
    m.multiband.setControls (controls);
    m.punch.setParams (s.punchOn, s.punch);
    m.catchLimiter.setTruePeak (s.truePeak);

    // Longer calls go through in pieces of the prepared size; every stage is block-size invariant.
    Impl::Gathered g;
    for (int done = 0; done < numSamples;)
    {
        const int n = std::min (m.maxBlock, numSamples - done);
        m.processChunk (io, done, n, s, g);
        done += n;
    }

    MeterFrame& f = m.meters;
    for (int ch = 0; ch < m.numChannels; ++ch)
    {
        f.inputPeak[ch] = g.inputPeak[ch];
        f.outputPeak[ch] = g.outputPeak[ch];

        // Input peak against output peak, both at the input's level and aligned in time. Lift can
        // make the output the larger one, which is no reduction. A difference of logarithms: the
        // ratio itself can overflow.
        if (g.dryPeak[ch] > 0.0f && g.processedPeak[ch] > 0.0f)
            f.totalReductionDb = std::max (f.totalReductionDb, linToDb (g.dryPeak[ch]) - linToDb (g.processedPeak[ch]));
    }

    for (int b = 0; b < kNumBands; ++b)
        f.bandReductionDb[b] = g.bandGr[b];

    f.catchReductionDb = g.catchGr;
    f.liftDb = g.lift;
    f.speed = static_cast<float> (g.speedSum / numSamples);
}

const MeterFrame& Limiter::meters() const noexcept { return impl_->meters; }

} // namespace lufsmaxx
