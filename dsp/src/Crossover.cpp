// Crossover: linear-phase split into four bands whose sum is the delayed input.
//
// Three low-pass FIR filters of the same odd length N, one per band edge, run on the input.
// All three delay by the same C = (N - 1) / 2 samples, so their outputs can be subtracted from
// each other and from the equally delayed input:
//
//   band 0 = y0,   band 1 = y1 - y0,   band 2 = y2 - y1,   band 3 = delayed input - y2.
//
// Whatever the filters do, the four bands add up to the delayed input again.
//
// The filters are long (about 20 ms), so they run as a uniformly partitioned FFT convolution:
// the input is taken in blocks of P samples, each filter is cut into K pieces of P taps, and one
// delay line of input spectra per channel serves all three filters. A block costs one forward
// transform and three inverse transforms per channel. Results are handed out one block later,
// which adds P samples to the delay: latency() = C + P.

#include "lufsmaxx/Crossover.h"

#include <algorithm>
#include <cmath>

#include "lufsmaxx/util/Window.h"

#if defined(_MSC_VER)
 #define LUFSMAXX_RESTRICT __restrict
#else
 #define LUFSMAXX_RESTRICT __restrict__
#endif

namespace lufsmaxx {

namespace {

// Limits that keep any tuning usable. They do nothing at sensible settings.
constexpr double kMinEdgeHz = 10.0;             // band edges stay above this ...
constexpr double kMaxEdgePerRate = 0.45;        // ... and below this fraction of the sample rate
constexpr double kMinWidthOct = 1.0e-3;         // a narrower transition is a step anyway
constexpr int kDesignGridPerTap = 4;            // points of the design grid per FIR tap (at least)
constexpr int kMinTaps = 3;
constexpr int kMaxTaps = RealFft::kMaxSize / kDesignGridPerTap - 1;     // the design grid must fit one transform
constexpr int kMinPartition = RealFft::kMinSize / 2;
constexpr int kMaxPartition = RealFft::kMaxSize / 2;

/** Wanted low-pass gain at `hz`: 1 below the transition, 0 above it, and a raised cosine on a
    logarithmic frequency axis across it. The transition is centred on edgeHz (gain 0.5 there). */
double lowpassTarget (double hz, double edgeHz, double widthOct)
{
    if (hz <= 0.0)
        return 1.0;

    const double position = std::log2 (hz / edgeHz) / widthOct + 0.5;   // 0 .. 1 across the transition
    if (position <= 0.0)
        return 1.0;
    if (position >= 1.0)
        return 0.0;
    return 0.5 + 0.5 * std::cos (kPiD * position);
}

/** sum += x * h for `count` complex values held as split real and imaginary arrays. */
inline void accumulateProduct (float* LUFSMAXX_RESTRICT sumRe, float* LUFSMAXX_RESTRICT sumIm,
                               const float* LUFSMAXX_RESTRICT xRe, const float* LUFSMAXX_RESTRICT xIm,
                               const float* LUFSMAXX_RESTRICT hRe, const float* LUFSMAXX_RESTRICT hIm,
                               int count) noexcept
{
    for (int i = 0; i < count; ++i)
    {
        sumRe[i] += xRe[i] * hRe[i] - xIm[i] * hIm[i];
        sumIm[i] += xRe[i] * hIm[i] + xIm[i] * hRe[i];
    }
}

} // namespace

void Crossover::prepare (double sampleRate, int numChannels, int /*maxBlockSize: any size works*/,
                         const CrossoverTuning& tuning)
{
    sampleRate_ = sampleRate;
    numChannels_ = std::clamp (numChannels, 1, kMaxChannels);

    const int factor = rateFactor (sampleRate);

    // Odd length, so that the delay is a whole number of samples.
    taps_ = std::clamp ((std::clamp (tuning.taps48k, 0, kMaxTaps) + 1) * factor - 1, kMinTaps, kMaxTaps) | 1;
    centre_ = (taps_ - 1) / 2;

    partition_ = std::clamp (nextPow2 (std::clamp (tuning.partition48k, 1, kMaxPartition)) * factor, kMinPartition, kMaxPartition);
    numPartitions_ = (taps_ + partition_ - 1) / partition_;
    bins_ = partition_ + 1;
    latency_ = centre_ + partition_;

    // A partition needs the last 2 P input samples for its transform and the P samples that
    // lie centre_ back for the top band.
    historyLength_ = std::max (centre_ + partition_, 2 * partition_);

    fft_.prepare (2 * partition_);

    // ---- Filter design -----------------------------------------------------------------------
    // Each low-pass starts as a wanted gain on a dense frequency grid, real and even, so its
    // inverse transform is an impulse response that is even about n = 0. Tap centre_ + m of the
    // filter is sample m of that response (and so is tap centre_ - m): only one half is kept,
    // which makes the filters exactly symmetric. A Kaiser window brings the response smoothly
    // to zero at both ends.
    double edgeHz[kNumFilters];
    for (int f = 0; f < kNumFilters; ++f)
    {
        edgeHz[f] = std::clamp (static_cast<double> (tuning.freqHz[f]), kMinEdgeHz, kMaxEdgePerRate * sampleRate);
        if (f > 0)
            edgeHz[f] = std::max (edgeHz[f], edgeHz[f - 1]);    // bands keep their order
    }
    const double widthOct = std::max (static_cast<double> (tuning.widthOct), kMinWidthOct);

    RealFft designFft;
    designFft.prepare (kDesignGridPerTap * taps_);
    const int gridSize = designFft.size();
    const int gridBins = gridSize / 2 + 1;

    std::vector<float> targetRe (static_cast<size_t> (gridBins));
    std::vector<float> targetIm (static_cast<size_t> (gridBins), 0.0f);
    std::vector<float> response (static_cast<size_t> (gridSize));
    std::vector<float> window (static_cast<size_t> (taps_));
    kaiserWindow (window.data(), taps_, std::max (0.0, static_cast<double> (tuning.kaiserBeta)));

    const int halfLength = centre_ + 1;
    halfTaps_.assign (static_cast<size_t> (kNumFilters * halfLength), 0.0f);

    for (int f = 0; f < kNumFilters; ++f)
    {
        for (int k = 0; k < gridBins; ++k)
            targetRe[static_cast<size_t> (k)] = static_cast<float> (lowpassTarget (k * sampleRate / gridSize, edgeHz[f], widthOct));

        designFft.inverse (targetRe.data(), targetIm.data(), response.data());

        float* half = halfTaps_.data() + f * halfLength;
        for (int m = 0; m < halfLength; ++m)
            half[m] = response[static_cast<size_t> (m)] * window[static_cast<size_t> (centre_ + m)];
    }

    // ---- Spectra of the tap partitions ---------------------------------------------------------
    // Piece k of a filter holds taps k P .. k P + P - 1, followed by P zeros. With the zeros,
    // the second half of each 2 P-sample result is free of wrap-around.
    const size_t filterValues = static_cast<size_t> (kNumFilters * numPartitions_ * bins_);
    filterRe_.assign (filterValues, 0.0f);
    filterIm_.assign (filterValues, 0.0f);

    std::vector<float> piece (static_cast<size_t> (2 * partition_));
    for (int f = 0; f < kNumFilters; ++f)
    {
        const float* half = halfTaps_.data() + f * halfLength;
        for (int k = 0; k < numPartitions_; ++k)
        {
            std::fill (piece.begin(), piece.end(), 0.0f);
            for (int i = 0; i < partition_; ++i)
            {
                const int tap = k * partition_ + i;
                if (tap < taps_)
                    piece[static_cast<size_t> (i)] = half[std::abs (tap - centre_)];
            }
            const int at = (f * numPartitions_ + k) * bins_;
            fft_.forward (piece.data(), filterRe_.data() + at, filterIm_.data() + at);
        }
    }

    // ---- State and scratch ---------------------------------------------------------------------
    history_.assign (static_cast<size_t> (numChannels_ * historyLength_), 0.0f);
    const size_t lineValues = static_cast<size_t> (numChannels_ * numPartitions_ * bins_);
    lineRe_.assign (lineValues, 0.0f);
    lineIm_.assign (lineValues, 0.0f);
    bandOut_.assign (static_cast<size_t> (numChannels_ * kNumBands * partition_), 0.0f);

    sumRe_.assign (static_cast<size_t> (bins_), 0.0f);
    sumIm_.assign (static_cast<size_t> (bins_), 0.0f);
    timeA_.assign (static_cast<size_t> (2 * partition_), 0.0f);
    timeB_.assign (static_cast<size_t> (2 * partition_), 0.0f);

    reset();
}

void Crossover::reset()
{
    std::fill (history_.begin(), history_.end(), 0.0f);
    std::fill (lineRe_.begin(), lineRe_.end(), 0.0f);
    std::fill (lineIm_.begin(), lineIm_.end(), 0.0f);
    std::fill (bandOut_.begin(), bandOut_.end(), 0.0f);
    fill_ = 0;
    newest_ = 0;
}

int Crossover::latency() const noexcept { return latency_; }

void Crossover::process (const float* const* x, float* const* const* bands, int numSamples) noexcept
{
    if (partition_ == 0)
        return;     // not prepared

    // Input is collected into the tail of the history while the results of the previous
    // partition are handed out from the same position. Work is done only when a partition is
    // complete, at the same input samples however the caller cuts its blocks: that is what
    // makes the output independent of the block size.
    int done = 0;
    while (done < numSamples)
    {
        const int count = std::min (numSamples - done, partition_ - fill_);

        for (int ch = 0; ch < numChannels_; ++ch)
        {
            float* collect = history_.data() + ch * historyLength_ + (historyLength_ - partition_) + fill_;
            std::copy_n (x[ch] + done, count, collect);

            const float* ready = bandOut_.data() + ch * kNumBands * partition_ + fill_;
            for (int b = 0; b < kNumBands; ++b)
                std::copy_n (ready + b * partition_, count, bands[b][ch] + done);
        }

        fill_ += count;
        done += count;

        if (fill_ == partition_)
        {
            newest_ = newest_ + 1 < numPartitions_ ? newest_ + 1 : 0;
            for (int ch = 0; ch < numChannels_; ++ch)
            {
                runPartition (ch);

                // Make room for the next partition: everything moves P samples into the past.
                float* history = history_.data() + ch * historyLength_;
                std::copy (history + partition_, history + historyLength_, history);
            }
            fill_ = 0;
        }
    }
}

void Crossover::runPartition (int channel) noexcept
{
    const float* history = history_.data() + channel * historyLength_;
    float* lineRe = lineRe_.data() + channel * numPartitions_ * bins_;
    float* lineIm = lineIm_.data() + channel * numPartitions_ * bins_;

    // Spectrum of the newest frame: the previous partition followed by the one just completed.
    fft_.forward (history + historyLength_ - 2 * partition_, lineRe + newest_ * bins_, lineIm + newest_ * bins_);

    float* out = bandOut_.data() + channel * kNumBands * partition_;
    float* current = timeA_.data();
    float* previous = timeB_.data();    // output frame of the low-pass one edge down

    for (int f = 0; f < kNumFilters; ++f)
    {
        // Piece k of the filter meets the frame that ended k partitions ago.
        std::fill (sumRe_.begin(), sumRe_.end(), 0.0f);
        std::fill (sumIm_.begin(), sumIm_.end(), 0.0f);
        for (int k = 0; k < numPartitions_; ++k)
        {
            const int slot = newest_ - k >= 0 ? newest_ - k : newest_ - k + numPartitions_;
            const int piece = (f * numPartitions_ + k) * bins_;
            accumulateProduct (sumRe_.data(), sumIm_.data(), lineRe + slot * bins_, lineIm + slot * bins_,
                               filterRe_.data() + piece, filterIm_.data() + piece, bins_);
        }

        fft_.inverse (sumRe_.data(), sumIm_.data(), current);

        // The first half of the frame is wrapped around; the second half is this partition's
        // low-pass output.
        const float* lowpass = current + partition_;
        float* band = out + f * partition_;
        if (f == 0)
        {
            std::copy_n (lowpass, partition_, band);
        }
        else
        {
            const float* below = previous + partition_;
            for (int i = 0; i < partition_; ++i)
                band[i] = lowpass[i] - below[i];
        }
        std::swap (current, previous);
    }

    // Top band: what the highest low-pass leaves of the input, delayed like the filters.
    const float* delayed = history + historyLength_ - partition_ - centre_;
    const float* below = previous + partition_;
    float* top = out + kNumFilters * partition_;
    for (int i = 0; i < partition_; ++i)
        top[i] = delayed[i] - below[i];
}

double Crossover::zeroPhaseResponse (int filter, double radiansPerSample) const noexcept
{
    // A symmetric filter's response is e^{-j w C} times the real number
    //   h[C] + 2 sum_{m = 1 .. C} h[C + m] cos (m w).
    // cos (m w) comes from a phasor turned by w per tap, in double precision: over a few
    // thousand taps it stays accurate to about 1e-12.
    const float* half = halfTaps_.data() + filter * (centre_ + 1);
    const double stepCos = std::cos (radiansPerSample);
    const double stepSin = std::sin (radiansPerSample);

    double c = 1.0, s = 0.0, sum = 0.0;
    for (int m = 1; m <= centre_; ++m)
    {
        const double turned = c * stepCos - s * stepSin;
        s = s * stepCos + c * stepSin;
        c = turned;
        sum += static_cast<double> (half[m]) * c;
    }
    return static_cast<double> (half[0]) + 2.0 * sum;
}

float Crossover::magnitude (int band, float hz) const noexcept
{
    if (taps_ == 0 || band < 0 || band >= kNumBands)
        return 0.0f;

    const double limited = hz > 0.0f ? std::min (static_cast<double> (hz), 0.5 * sampleRate_) : 0.0;
    const double w = 2.0 * kPiD * limited / sampleRate_;

    // Every path has the same delay, so the common factor e^{-j w C} drops out of the
    // magnitude and the band responses are differences of real numbers. The delayed input
    // (the upper side of the top band) is 1.
    const double lower = band > 0 ? zeroPhaseResponse (band - 1, w) : 0.0;
    const double upper = band < kNumFilters ? zeroPhaseResponse (band, w) : 1.0;
    return static_cast<float> (std::abs (upper - lower));
}

} // namespace lufsmaxx

#undef LUFSMAXX_RESTRICT
