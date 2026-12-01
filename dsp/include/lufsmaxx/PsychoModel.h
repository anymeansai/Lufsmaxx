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

    template <class V> void visit (V&& v)
    {
        v ("fullScaleDbSpl", fullScaleDbSpl); v ("bandsPerBark", bandsPerBark);
        v ("lowestHz", lowestHz); v ("highestHz", highestHz);
        v ("forwardMaskMinSec", forwardMaskMinSec); v ("forwardMask100HzSec", forwardMask100HzSec);
        v ("maskOffsetMinDb", maskOffsetMinDb); v ("maskOffsetPerBarkDb", maskOffsetPerBarkDb);
        v ("tonalityDb", tonalityDb); v ("noiseBonusDb", noiseBonusDb);
        v ("onsetBonusDb", onsetBonusDb); v ("onsetSec", onsetSec);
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

private:
    std::vector<float> state_;      // implementer: replace with real members
    int numBands_ = 0;
};

} // namespace lufsmaxx
