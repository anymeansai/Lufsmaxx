#pragma once

#include <vector>

#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

/** Ear-model constants. Defaults are the published values of ITU-R BS.1387 (FFT ear model);
    the refinements at the end are LufsMaxx's own and are fitted by measurement. */
struct PsychoTuning
{
    float fullScaleDbSpl = 92.0f;       ///< listening level of a full-scale sine
    float bandsPerBark = 4.0f;
    float lowestHz = 20.0f;             ///< lower edge of the first band
    float highestHz = 20000.0f;         ///< upper edge of the last band (clamped to Nyquist)
    float forwardMaskMinSec = 0.008f;   ///< BS.1387 tau_min
    float forwardMask100HzSec = 0.030f; ///< BS.1387 tau_100
    float maskOffsetMinDb = 3.0f;       ///< masking offset: max(maskOffsetMinDb, maskOffsetPerBarkDb * bark)
    float maskOffsetPerBarkDb = 0.25f;

    float tonalityDb = 0.0f;            ///< mask lowered by up to this much for tonal maskers (0 = off)
    float noiseBonusDb = 0.0f;          ///< mask raised by up to this much for noise-like maskers (0 = off)
    float onsetBonusDb = 0.0f;          ///< extra masking right at onsets (0 = off)
    float onsetSec = 0.05f;             ///< how long the onset bonus lasts

    float tonalityWidthBark = 1.0f;         ///< spectral flatness is measured over the band plus this much either side
    float tonalityNoiseFlatnessDb = -3.0f;  ///< flatness at or above this is fully noise-like (tonality 0)
    float tonalityToneFlatnessDb = -30.0f;  ///< flatness at or below this is fully tonal (tonality 1)
    float tonalitySmoothSec = 0.05f;        ///< one-pole smoothing of the tonality over time
    float onsetThresholdDb = 6.0f;          ///< a band is at an onset when it exceeds its own slow average by this much
    float onsetAverageSec = 0.1f;           ///< time constant of that slow average

    template <class V> void visit (V&& v)
    {
        v ("fullScaleDbSpl", fullScaleDbSpl); v ("bandsPerBark", bandsPerBark);
        v ("lowestHz", lowestHz); v ("highestHz", highestHz);
        v ("forwardMaskMinSec", forwardMaskMinSec); v ("forwardMask100HzSec", forwardMask100HzSec);
        v ("maskOffsetMinDb", maskOffsetMinDb); v ("maskOffsetPerBarkDb", maskOffsetPerBarkDb);
        v ("tonalityDb", tonalityDb); v ("noiseBonusDb", noiseBonusDb);
        v ("onsetBonusDb", onsetBonusDb); v ("onsetSec", onsetSec);
        v ("tonalityWidthBark", tonalityWidthBark);
        v ("tonalityNoiseFlatnessDb", tonalityNoiseFlatnessDb); v ("tonalityToneFlatnessDb", tonalityToneFlatnessDb);
        v ("tonalitySmoothSec", tonalitySmoothSec);
        v ("onsetThresholdDb", onsetThresholdDb); v ("onsetAverageSec", onsetAverageSec);
    }
};

/** Masking threshold of one channel, one STFT frame at a time. One instance per channel (it has state). */
class PsychoModel
{
public:
    /** fftSize: STFT frame length (power of two); hopSize: frame advance; both in samples.
        Power spectra passed in are |X[k]|^2 of a Hann-windowed frame, k = 0..fftSize/2, where a
        full-scale sine gives a peak bin power of (fftSize/4)^2 (i.e. an un-normalised FFT). */
    void prepare (double sampleRate, int fftSize, int hopSize, const PsychoTuning& tuning);
    void reset();
    int numBands() const noexcept;
    /** Next frame of the masker. Writes numBands() mask energies. */
    void maskingThreshold (const float* powerSpectrum, float* maskOut) noexcept;
    /** Ear weighting + band grouping of any power spectrum (stateless). Same units as the mask. */
    void groupToBands (const float* powerSpectrum, float* bandsOut) const noexcept;
    /** Centre frequency of a band (centre on the Bark scale). 0 for a band that does not exist. */
    float bandCentreHz (int band) const noexcept;

private:
    /** The bins a band collects. Bins strictly between first and last count in full; the two
        end bins count by the fraction of their width that lies inside the band. */
    struct BandBins
    {
        int first = 0;
        int last = 0;
        float firstWeight = 0.0f;
        float lastWeight = 0.0f;    ///< unused (0) when the band lies inside a single bin
    };

    float bandEnergy (const float* powerSpectrum, int band) const noexcept;
    void spreadBands (const float* energy, float* spreadOut) noexcept;
    void updateTonality (const float* powerSpectrum) noexcept;
    void applyRefinements (const float* powerSpectrum, float* mask) noexcept;

    int numBands_ = 0;
    int numBins_ = 0;

    // Fixed after prepare().
    std::vector<float> binWeight_;          // per bin: level scaling times outer and middle ear weighting
    std::vector<BandBins> bandBins_;
    std::vector<float> centreHz_;
    std::vector<float> internalNoise_;
    std::vector<float> upperSlopeBase_;     // upper slope of a masker at 0 dB, dB per Bark
    std::vector<float> lowerArea_;          // sum of a masker's lower skirt over the bands below it
    std::vector<float> spreadNorm_;         // 1 / (spreading of a flat unit spectrum)
    std::vector<float> forwardKeep_;        // per-frame decay of the forward masking
    std::vector<float> offsetGain_;         // masking offset as a factor
    float upperSlopePerNeper_ = 0.0f;       // how much the upper slope flattens per neper of masker energy
    float neperPerSlopeDb_ = 0.0f;          // nepers of attenuation per band step for 1 dB per Bark of slope
    float lowerRatio_ = 0.0f;               // per-band factor of the lower skirt, compressed domain
    float reachFloorNeper_ = 0.0f;          // where a masker's upper skirt is cut off, compressed domain

    // Refinements (all unused while their tuning values are 0).
    bool tonalityOn_ = false;
    bool onsetOn_ = false;
    std::vector<int> segmentStart_;         // bins whose centre lies in band i: segmentStart_[i] .. segmentStart_[i+1]-1
    int tonalityHalfWidth_ = 0;             // bands either side that count as "around" a band
    float tonalityKeep_ = 0.0f;             // per-frame decay of the tonality smoother
    float tonalityNoiseFlatnessDb_ = 0.0f;
    float tonalityPerFlatnessDb_ = 0.0f;    // tonality gained per dB of flatness below the noise end
    float tonalityDb_ = 0.0f;
    float noiseBonusDb_ = 0.0f;
    float onsetBonusDb_ = 0.0f;
    float onsetRatio_ = 1.0f;               // energy ratio over the slow average that counts as an onset
    float onsetKeep_ = 0.0f;                // per-frame decay of the slow band average
    float onsetStep_ = 1.0f;                // share of the onset bonus that goes away per frame

    // State.
    std::vector<float> forward_;            // forward masking energy
    std::vector<float> tonality_;           // smoothed tonality, 0..1
    std::vector<float> slowEnergy_;         // slow average of each band's energy
    std::vector<float> onsetLeft_;          // share of the onset bonus still in force, 0..1

    // Scratch, sized in prepare().
    std::vector<float> band_;               // band energies of the current frame
    std::vector<float> excitation_;         // band energies plus internal noise
    std::vector<float> spread_;             // after frequency spreading
    std::vector<float> compressed_;         // normalised masker energies in the compressed domain
    std::vector<float> accum_;              // sum of the skirts in the compressed domain
    std::vector<float> segmentSum_;         // tonality: sum of bin powers per band segment
    std::vector<float> segmentLogSum_;      // tonality: sum of log bin powers per band segment
};

} // namespace lufsmaxx
