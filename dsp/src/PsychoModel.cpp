// PsychoModel: masking threshold per auditory band, after the FFT ear model of ITU-R BS.1387,
// generalised to any sample rate and FFT size.
//
// Per frame: level scaling and ear weighting per bin, grouping into bands on the Bark scale,
// internal noise, level-dependent frequency spreading, forward masking, masking offset, and
// then the two optional refinements (tonality and onsets).

#include "lufsmaxx/PsychoModel.h"

#include <algorithm>
#include <cmath>

// Building with LUFSMAXX_PSYCHO_NO_REFINEMENTS=1 leaves the tonality and onset code out
// altogether. The test-suite uses this to prove that refinements set to 0 change nothing.
#ifndef LUFSMAXX_PSYCHO_NO_REFINEMENTS
 #define LUFSMAXX_PSYCHO_NO_REFINEMENTS 0
#endif

namespace lufsmaxx {

namespace {

// ---- Published constants of the BS.1387 FFT ear model ----------------------------------------

// Bark scale: z = 7 asinh (f / 650).
constexpr double kBarkScale = 7.0;
constexpr double kBarkCornerHz = 650.0;

// Outer and middle ear weighting in dB, f in kHz:
// -0.6 * 3.64 f^-0.8 + 6.5 exp (-0.6 (f - 3.3)^2) - 1e-3 f^3.6.
constexpr double kEarLowDb = -0.6 * 3.64;
constexpr double kEarLowPower = -0.8;
constexpr double kEarPeakDb = 6.5;
constexpr double kEarPeakSharpness = -0.6;
constexpr double kEarPeakKHz = 3.3;
constexpr double kEarHighDb = -1.0e-3;
constexpr double kEarHighPower = 3.6;

// Internal ear noise per band: 10^(0.4 * 0.364 (fc / 1 kHz)^-0.8).
constexpr double kNoiseScale = 0.4 * 0.364;
constexpr double kNoisePower = -0.8;

// Spreading: 27 dB per Bark toward lower bands; (24 + 230 / fc - 0.2 L) dB per Bark toward
// higher bands, never flatter than 4 dB per Bark.
constexpr double kLowerSlopeDb = 27.0;
constexpr double kUpperSlopeDb = 24.0;
constexpr double kUpperSlopeHz = 230.0;
constexpr double kUpperSlopePerLevelDb = 0.2;
constexpr float kUpperSlopeMinDb = 4.0f;

// Maskers add up as energies raised to the power 0.4. The way back, the power 2.5, is written
// out as x * x * sqrt (x) in fromCompressed() and has to change with this constant.
constexpr float kCompression = 0.4f;

// Forward masking: the time constant is tau_min + (100 Hz / fc) (tau_100 - tau_min).
constexpr double kForwardRefHz = 100.0;

// The formulas above grow without bound toward 0 Hz, so they are evaluated no lower than this.
constexpr double kMinFormulaHz = 20.0;

// ---- Numerical guards ------------------------------------------------------------------------

constexpr float kBandFloor = 1.0e-12f;      // smallest band energy the masker path works with
constexpr float kBinFloor = 1.0e-12f;       // same for single bins (tonality)
constexpr float kEnergyCeiling = 1.0e25f;   // far above any real signal; keeps the state finite whatever comes in
constexpr double kFlushBelow = 1.0e-30;     // bin weights and grouped energies smaller than this are exact zeros
constexpr float kSettleRelative = 1.0e-6f;  // a follower this close to its target lands on it
constexpr double kReachFloorDb = -100.0;    // a masker's upper skirt ends where it has fallen to this level
constexpr double kSliverBands = 1.0e-9;     // a last band narrower than this is rounding, not a band
constexpr double kMinBandsPerBark = 1.0;
constexpr double kMaxBandsPerBark = 32.0;
constexpr double kMinFlatnessRangeDb = 1.0e-3;
constexpr double kMaxBoostDb = 30.0;        // no tuning value may raise the mask by more than this
constexpr double kMaxCutDb = 200.0;         // nor lower it by more than this

constexpr double kLn10 = 2.302585092994045684;
constexpr double kNeperPerDbD = kLn10 / 10.0;                   // energy ratio: dB -> natural log
constexpr float kNeperPerDb = static_cast<float> (kNeperPerDbD);
constexpr float kDbPerNeper = static_cast<float> (10.0 / kLn10);

double hzToBark (double hz) noexcept { return kBarkScale * std::asinh (hz / kBarkCornerHz); }
double barkToHz (double bark) noexcept { return kBarkCornerHz * std::sinh (bark / kBarkScale); }

double earWeightDb (double hz) noexcept
{
    const double khz = std::max (hz, kMinFormulaHz) / 1000.0;
    const double offPeak = khz - kEarPeakKHz;
    return kEarLowDb * std::pow (khz, kEarLowPower)
         + kEarPeakDb * std::exp (kEarPeakSharpness * offPeak * offPeak)
         + kEarHighDb * std::pow (khz, kEarHighPower);
}

double dbToEnergy (double db) noexcept { return std::pow (10.0, db / 10.0); }

/** Clamp for tuning values. Anything that is not a number counts as the lower bound. */
double bounded (double v, double lo, double hi) noexcept { return v > lo ? (v < hi ? v : hi) : lo; }

/** Clamp for audio-rate values, with the same treatment of NaN. */
inline float limited (float v, float lo, float hi) noexcept { return v > lo ? (v < hi ? v : hi) : lo; }

inline bool isActive (float tuningDb) noexcept { return std::isfinite (tuningDb) && tuningDb != 0.0f; }

/** Per-frame factor of a one-pole follower with the given time constant. 0 follows at once. */
float keepFactor (double frameSeconds, double tauSeconds) noexcept
{
    return tauSeconds > 0.0 ? static_cast<float> (std::exp (-frameSeconds / tauSeconds)) : 0.0f;
}

/** One frame of a one-pole follower: the distance to the target shrinks by `keep`.
    Written as target + keep * distance so that rounding can never carry the state past the
    target, and once the state is within kSettleRelative of the target (relative to `scale`) it
    lands on it. A steady input therefore always leads to the same resting state, whatever came
    before, and nothing is left to decay into denormals. */
inline float follow (float state, float target, float keep, float scale) noexcept
{
    const float next = target + keep * (state - target);
    return std::abs (next - target) < kSettleRelative * scale ? target : next;
}

/** x^(1 / kCompression) for kCompression = 0.4. */
inline float fromCompressed (float x) noexcept { return x * x * std::sqrt (x); }

/** Adds start * ratio^n to accum[n] for n = 0 .. length-1.
    Four interleaved series, so the multiplies do not form one long dependency chain. */
inline void addSkirt (float* accum, int length, float start, float ratio) noexcept
{
    const float ratio2 = ratio * ratio;
    const float ratio4 = ratio2 * ratio2;
    float v0 = start;
    float v1 = start * ratio;
    float v2 = start * ratio2;
    float v3 = v1 * ratio2;

    int n = 0;
    for (; n + 4 <= length; n += 4)
    {
        accum[n] += v0;
        accum[n + 1] += v1;
        accum[n + 2] += v2;
        accum[n + 3] += v3;
        v0 *= ratio4;
        v1 *= ratio4;
        v2 *= ratio4;
        v3 *= ratio4;
    }

    if (n < length)     accum[n] += v0;
    if (n + 1 < length) accum[n + 1] += v1;
    if (n + 2 < length) accum[n + 2] += v2;
}

} // namespace

//==============================================================================================

void PsychoModel::prepare (double sampleRate, int fftSize, int hopSize, const PsychoTuning& tuning)
{
    *this = PsychoModel();

    if (! (sampleRate > 0.0) || fftSize < 2 || hopSize < 1)
        return;

    const double binHz = sampleRate / fftSize;
    const double nyquist = 0.5 * sampleRate;
    const int numBins = fftSize / 2 + 1;

    // ---- Band layout: equal steps on the Bark scale, the last band takes what is left ---------
    const double bandsPerBark = bounded (tuning.bandsPerBark, kMinBandsPerBark, kMaxBandsPerBark);
    const double lowHz = bounded (tuning.lowestHz, 0.0, nyquist);
    const double highHz = bounded (tuning.highestHz, lowHz, nyquist);
    const double lowBark = hzToBark (lowHz);
    const double highBark = hzToBark (highHz);
    const double spanBands = (highBark - lowBark) * bandsPerBark;

    if (! (spanBands > kSliverBands))
        return;

    const int nb = static_cast<int> (std::ceil (spanBands - kSliverBands));
    const auto count = static_cast<size_t> (nb);

    const auto edgeBark = [&] (int i) { return i >= nb ? highBark : lowBark + i / bandsPerBark; };
    const auto edgeHz = [&] (int i) { return i <= 0 ? lowHz : (i >= nb ? highHz : barkToHz (edgeBark (i))); };

    // ---- Steps 1 and 2 folded into one factor per bin -----------------------------------------
    // A full-scale sine peaks at (N/4)^2 and stands for fullScaleDbSpl.
    const double quarter = 0.25 * fftSize;
    const double levelScale = dbToEnergy (bounded (tuning.fullScaleDbSpl, -200.0, 200.0)) / (quarter * quarter);

    binWeight_.resize (static_cast<size_t> (numBins));
    for (int k = 0; k < numBins; ++k)
    {
        const double w = levelScale * dbToEnergy (earWeightDb (k * binHz));
        binWeight_[static_cast<size_t> (k)] = w >= kFlushBelow ? static_cast<float> (w) : 0.0f;
    }

    // ---- Step 3: which bins each band collects ------------------------------------------------
    // Bin k covers (k - 0.5) .. (k + 0.5) bin widths. Shifted by half a bin it covers k .. k + 1,
    // so the whole part of a shifted band edge names the bin the edge falls in.
    bandBins_.resize (count);
    centreHz_.resize (count);
    segmentStart_.resize (count + 1);

    for (int i = 0; i < nb; ++i)
    {
        const double lower = edgeHz (i) / binHz + 0.5;
        const double upper = edgeHz (i + 1) / binHz + 0.5;
        BandBins& b = bandBins_[static_cast<size_t> (i)];
        b.first = std::clamp (static_cast<int> (std::floor (lower)), 0, numBins - 1);
        b.last = std::clamp (static_cast<int> (std::floor (upper)), b.first, numBins - 1);

        if (b.first == b.last)
        {
            b.firstWeight = static_cast<float> (std::max (0.0, upper - lower));
            b.lastWeight = 0.0f;
        }
        else
        {
            b.firstWeight = static_cast<float> (std::clamp (b.first + 1.0 - lower, 0.0, 1.0));
            b.lastWeight = static_cast<float> (std::clamp (upper - b.last, 0.0, 1.0));
        }

        centreHz_[static_cast<size_t> (i)] = static_cast<float> (barkToHz (0.5 * (edgeBark (i) + edgeBark (i + 1))));
    }

    // The same split without fractions, for the tonality estimate: a bin belongs to the band
    // its centre frequency lies in.
    for (int i = 0; i <= nb; ++i)
    {
        const int start = std::clamp (static_cast<int> (std::ceil (edgeHz (i) / binHz)), 0, numBins);
        segmentStart_[static_cast<size_t> (i)] = i > 0 ? std::max (start, segmentStart_[static_cast<size_t> (i - 1)]) : start;
    }

    // ---- Steps 4 to 7: everything that does not depend on the signal --------------------------
    internalNoise_.resize (count);
    upperSlopeBase_.resize (count);
    lowerArea_.resize (count);
    forwardKeep_.resize (count);
    offsetGain_.resize (count);

    const double neperPerSlopeDb = kNeperPerDbD / bandsPerBark;     // per band step, for 1 dB per Bark
    const double lowerStepRatio = std::exp (-kLowerSlopeDb * neperPerSlopeDb);
    const double frameSeconds = hopSize / sampleRate;
    double lowerArea = 0.0;

    for (int i = 0; i < nb; ++i)
    {
        const auto idx = static_cast<size_t> (i);
        const double fc = std::max (static_cast<double> (centreHz_[idx]), kMinFormulaHz);

        internalNoise_[idx] = static_cast<float> (std::pow (10.0, kNoiseScale * std::pow (fc / 1000.0, kNoisePower)));
        upperSlopeBase_[idx] = static_cast<float> (kUpperSlopeDb + kUpperSlopeHz / fc);

        // Sum of the lower skirt over the i bands below, as energy: r + r^2 + ... + r^i.
        lowerArea_[idx] = static_cast<float> (lowerArea);
        lowerArea = lowerStepRatio * (1.0 + lowerArea);

        const double tau = tuning.forwardMaskMinSec
                         + (kForwardRefHz / fc) * (static_cast<double> (tuning.forwardMask100HzSec) - tuning.forwardMaskMinSec);
        forwardKeep_[idx] = keepFactor (frameSeconds, tau);

        const double offsetDb = std::max (static_cast<double> (tuning.maskOffsetMinDb),
                                          tuning.maskOffsetPerBarkDb * (i / bandsPerBark));
        offsetGain_[idx] = static_cast<float> (dbToEnergy (-bounded (offsetDb, -kMaxBoostDb, kMaxCutDb)));
    }

    upperSlopePerNeper_ = static_cast<float> (kUpperSlopePerLevelDb * 10.0 / kLn10);
    neperPerSlopeDb_ = static_cast<float> (neperPerSlopeDb);
    lowerRatio_ = static_cast<float> (std::exp (-kCompression * kLowerSlopeDb * neperPerSlopeDb));
    reachFloorNeper_ = static_cast<float> (kCompression * kReachFloorDb * kNeperPerDbD);

    // ---- Step 8: refinements ------------------------------------------------------------------
   #if ! LUFSMAXX_PSYCHO_NO_REFINEMENTS
    tonalityOn_ = isActive (tuning.tonalityDb) || isActive (tuning.noiseBonusDb);
    onsetOn_ = isActive (tuning.onsetBonusDb);
   #endif

    tonalityDb_ = isActive (tuning.tonalityDb) ? static_cast<float> (bounded (tuning.tonalityDb, -kMaxBoostDb, kMaxCutDb)) : 0.0f;
    noiseBonusDb_ = isActive (tuning.noiseBonusDb) ? static_cast<float> (bounded (tuning.noiseBonusDb, -kMaxCutDb, kMaxBoostDb)) : 0.0f;
    tonalityHalfWidth_ = roundToInt (bounded (tuning.tonalityWidthBark, 0.0, 1000.0) * bandsPerBark);
    tonalityKeep_ = keepFactor (frameSeconds, tuning.tonalitySmoothSec);
    tonalityNoiseFlatnessDb_ = static_cast<float> (bounded (tuning.tonalityNoiseFlatnessDb, -200.0, 0.0));
    tonalityPerFlatnessDb_ = static_cast<float> (1.0 / std::max (kMinFlatnessRangeDb,
                                 static_cast<double> (tonalityNoiseFlatnessDb_) - bounded (tuning.tonalityToneFlatnessDb, -200.0, 0.0)));

    onsetBonusDb_ = isActive (tuning.onsetBonusDb) ? static_cast<float> (bounded (tuning.onsetBonusDb, -kMaxCutDb, kMaxBoostDb)) : 0.0f;
    onsetRatio_ = static_cast<float> (dbToEnergy (bounded (tuning.onsetThresholdDb, 0.0, 200.0)));
    onsetKeep_ = keepFactor (frameSeconds, tuning.onsetAverageSec);
    onsetStep_ = tuning.onsetSec > 0.0f ? static_cast<float> (std::min (1.0, frameSeconds / tuning.onsetSec)) : 1.0f;

    // ---- State and scratch --------------------------------------------------------------------
    forward_.resize (count);
    tonality_.resize (count);
    slowEnergy_.resize (count);
    onsetLeft_.resize (count);
    band_.resize (count);
    excitation_.resize (count);
    spread_.resize (count);
    compressed_.resize (count);
    accum_.resize (count);
    segmentSum_.resize (count);
    segmentLogSum_.resize (count);

    numBins_ = numBins;
    numBands_ = nb;

    // Step 5 divides by the spreading of a flat unit spectrum, so that one maps to 1. Running the
    // real routine for it keeps both sides of that division in step, down to the rounding.
    spreadNorm_.assign (count, 1.0f);
    std::vector<float> unit (count, 1.0f);
    std::vector<float> flat (count, 1.0f);
    spreadBands (unit.data(), flat.data());

    for (size_t i = 0; i < count; ++i)
        spreadNorm_[i] = 1.0f / flat[i];

    reset();
}

void PsychoModel::reset()
{
    std::fill (forward_.begin(), forward_.end(), 0.0f);
    std::fill (tonality_.begin(), tonality_.end(), 0.0f);
    // Silence has the floor energy, so a model that starts on silence sees no onset.
    std::fill (slowEnergy_.begin(), slowEnergy_.end(), kBandFloor);
    std::fill (onsetLeft_.begin(), onsetLeft_.end(), 0.0f);
}

int PsychoModel::numBands() const noexcept { return numBands_; }

float PsychoModel::bandCentreHz (int band) const noexcept
{
    return band >= 0 && band < numBands_ ? centreHz_[static_cast<size_t> (band)] : 0.0f;
}

//==============================================================================================

inline float PsychoModel::bandEnergy (const float* powerSpectrum, int band) const noexcept
{
    const BandBins& b = bandBins_[static_cast<size_t> (band)];
    const float* weight = binWeight_.data();

    float sum = b.firstWeight * (powerSpectrum[b.first] * weight[b.first]);

    for (int k = b.first + 1; k < b.last; ++k)
        sum += powerSpectrum[k] * weight[k];

    if (b.last > b.first)
        sum += b.lastWeight * (powerSpectrum[b.last] * weight[b.last]);

    return sum;
}

void PsychoModel::groupToBands (const float* powerSpectrum, float* bandsOut) const noexcept
{
    // There is no floor here, so a signal that fades out would otherwise hand denormals to
    // whoever compares these energies with the mask. Far below anything audible they are zero.
    constexpr float flushBelow = static_cast<float> (kFlushBelow);

    for (int i = 0; i < numBands_; ++i)
    {
        const float energy = limited (bandEnergy (powerSpectrum, i), 0.0f, kEnergyCeiling);
        bandsOut[i] = energy >= flushBelow ? energy : 0.0f;
    }
}

void PsychoModel::maskingThreshold (const float* powerSpectrum, float* maskOut) noexcept
{
    const int nb = numBands_;
    float* band = band_.data();
    float* excitation = excitation_.data();
    float* spread = spread_.data();

    // Steps 1 to 4.
    for (int i = 0; i < nb; ++i)
    {
        band[i] = limited (bandEnergy (powerSpectrum, i), kBandFloor, kEnergyCeiling);
        excitation[i] = band[i] + internalNoise_[i];
    }

    // Step 5.
    spreadBands (excitation, spread);

    // Steps 6 and 7. forward_ decays toward the current spread energy; the mask follows
    // whichever of the two is larger.
    const float* keep = forwardKeep_.data();
    const float* offset = offsetGain_.data();
    float* forward = forward_.data();

    for (int i = 0; i < nb; ++i)
    {
        const float now = spread[i];
        const float held = follow (forward[i], now, keep[i], now);
        forward[i] = held;
        maskOut[i] = std::max (held, now) * offset[i];
    }

   #if ! LUFSMAXX_PSYCHO_NO_REFINEMENTS
    if (tonalityOn_ || onsetOn_)
        applyRefinements (powerSpectrum, maskOut);
   #endif
}

/** Step 5. energy: band energies including internal noise, all > 0. May be the same buffer as spreadOut.

    In the compressed domain (energy^0.4) a masker's skirts are geometric series, and maskers
    simply add. The lower skirt has the same ratio for every masker, so all lower skirts together
    are one backward recursion. The upper ratio depends on the masker's level, so each upper skirt
    is laid down on its own, as far as it stays above kReachFloorDb. The internal noise of every
    band is at least 0 dB, so what is cut off lies 100 dB under what the band holds anyway. */
void PsychoModel::spreadBands (const float* energy, float* spreadOut) noexcept
{
    const int nb = numBands_;
    float* compressed = compressed_.data();
    float* accum = accum_.data();

    std::fill (accum, accum + nb, 0.0f);

    for (int j = 0; j < nb; ++j)
    {
        const float logEnergy = std::log (energy[j]);
        const float slopeDb = std::max (kUpperSlopeMinDb, upperSlopeBase_[j] - upperSlopePerNeper_ * logEnergy);
        const float step = slopeDb * neperPerSlopeDb_;      // attenuation per band, natural log of energy
        const float bandsUp = static_cast<float> (nb - j);  // this band and the ones above it

        // The spreading function is normalised to a sum of 1 over the bands that exist:
        // lower skirt + own band + upper skirt, the last two as a closed-form geometric sum.
        const float area = lowerArea_[j] + (1.0f - std::exp (-step * bandsUp)) / (1.0f - std::exp (-step));

        const float logStart = kCompression * (logEnergy - std::log (area));
        const float start = std::exp (logStart);
        const float compressedStep = kCompression * step;
        const float reach = std::min (bandsUp, 1.0f + (logStart - reachFloorNeper_) / compressedStep);
        const int length = std::max (1, static_cast<int> (reach));

        compressed[j] = start;
        addSkirt (accum + j, length, start, std::exp (-compressedStep));
    }

    float fromAbove = 0.0f;     // what all higher maskers send down to the current band

    for (int i = nb - 1; i >= 0; --i)
    {
        const float total = accum[i] + fromAbove;
        fromAbove = (fromAbove + compressed[i]) * lowerRatio_;
        spreadOut[i] = fromCompressed (total) * spreadNorm_[i];
    }
}

//==============================================================================================

#if ! LUFSMAXX_PSYCHO_NO_REFINEMENTS

/** Tonality per band from the spectral flatness (geometric over arithmetic mean) of the
    ear-weighted bins in the band and its neighbours: near 0 dB for noise, very low for a tone. */
void PsychoModel::updateTonality (const float* powerSpectrum) noexcept
{
    const int nb = numBands_;
    const float* weight = binWeight_.data();
    const int* start = segmentStart_.data();

    // Sums per band first; the overlapping neighbourhoods are then a few additions each.
    for (int i = 0; i < nb; ++i)
    {
        float sum = 0.0f;
        float logSum = 0.0f;

        for (int k = start[i]; k < start[i + 1]; ++k)
        {
            const float p = limited (powerSpectrum[k] * weight[k], kBinFloor, kEnergyCeiling);
            sum += p;
            logSum += std::log (p);
        }

        segmentSum_[static_cast<size_t> (i)] = sum;
        segmentLogSum_[static_cast<size_t> (i)] = logSum;
    }

    for (int i = 0; i < nb; ++i)
    {
        const int lo = std::max (0, i - tonalityHalfWidth_);
        const int hi = std::min (nb - 1, i + tonalityHalfWidth_);
        const int bins = start[hi + 1] - start[lo];
        float target = 0.0f;    // fewer than two bins cannot tell a tone from noise: treat as noise

        if (bins > 1)
        {
            float sum = 0.0f;
            float logSum = 0.0f;

            for (int j = lo; j <= hi; ++j)
            {
                sum += segmentSum_[static_cast<size_t> (j)];
                logSum += segmentLogSum_[static_cast<size_t> (j)];
            }

            const float n = static_cast<float> (bins);
            const float flatnessDb = kDbPerNeper * (logSum / n - std::log (sum / n));
            target = limited ((tonalityNoiseFlatnessDb_ - flatnessDb) * tonalityPerFlatnessDb_, 0.0f, 1.0f);
        }

        float& t = tonality_[static_cast<size_t> (i)];
        t = follow (t, target, tonalityKeep_, 1.0f);
    }
}

/** Step 8, on the finished mask of this frame. Uses band_ (step 3) of the same frame. */
void PsychoModel::applyRefinements (const float* powerSpectrum, float* mask) noexcept
{
    const int nb = numBands_;

    if (tonalityOn_)
        updateTonality (powerSpectrum);

    for (int i = 0; i < nb; ++i)
    {
        const auto idx = static_cast<size_t> (i);
        float gainDb = 0.0f;

        if (tonalityOn_)
        {
            const float t = tonality_[idx];
            gainDb += noiseBonusDb_ * (1.0f - t) - tonalityDb_ * t;
        }

        if (onsetOn_)
        {
            // The band is compared with its average over the frames before this one.
            const float energy = band_[idx];

            if (energy > slowEnergy_[idx] * onsetRatio_)
                onsetLeft_[idx] = 1.0f;

            gainDb += onsetBonusDb_ * onsetLeft_[idx];
            onsetLeft_[idx] = std::max (0.0f, onsetLeft_[idx] - onsetStep_);
            slowEnergy_[idx] = follow (slowEnergy_[idx], energy, onsetKeep_, energy);
        }

        mask[i] *= std::exp (kNeperPerDb * gainDb);
    }
}

#endif // ! LUFSMAXX_PSYCHO_NO_REFINEMENTS

} // namespace lufsmaxx
