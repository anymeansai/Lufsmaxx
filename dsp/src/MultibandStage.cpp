// MultibandStage: the four-band limiter. Per chunk of at most maxBlock_ samples:
//
//   1. SpeedSelector on the input: one envelope-speed index per sample.
//   2. Crossover: four linear-phase bands per channel that sum to the input, delayed.
//   3. Ceiling: 1.0, or with True Peak on, lowered where the interpolated band sum peaks above 1.
//      Punch's drive (tuning.punch.driveMaxDb > 0): one boost per sample from the band sums of all
//      channels; the bands and the ceiling wait Ld for it, then every band is boosted by it.
//   4. BandAllocator per channel: how far each band must come down so the band sum fits the
//      ceiling. StereoLinker per band pulls the channels' demands together, the link blended
//      between the sustain and transient amounts by a TransientDetector on the input.
//      A second allocation on the linked bands adds whatever linking took outside the ceiling.
//   5. One EnvelopeBank per band and channel turns its demand into candidate gain reductions;
//      the selector index blends them.
//   6. The delayed bands times their gains. A repair allocation on these products, against the
//      ceiling of the same sample, then the sum.
//
// Every candidate of a bank is aligned and keeps the brick-wall guarantee, and a blend of them
// does too, so the index only decides how smooth the gain is, never whether the demand is met.
// That guarantee is per band, though, and the allocator's answer relies on more than that: it
// leaves the bands that pull the sum back alone and lets the others use the room they make. The
// envelopes lower those bands too wherever a neighbouring sample needed it (hold, attack, linking),
// which takes the room away again, and the sum can then land well outside the ceiling on
// transients. Step 6 allocates once more, on the bands exactly as they leave the gains, and applies
// whatever is missing per sample, with no envelope: only the bands pushing the overshoot come down,
// by no more than it takes, and the stage's output stays inside the ceiling. Acting without an
// envelope, it can distort, so tuning.repairOvershoot scales it: each band's gain moves linearly
// from 1 (no repair; the catch limiter after the stage takes what is left) to the repaired gain.
//
// The drive is applied before the allocator, so the stage limits the boosted bands like any others:
// a band that needs reducing takes its boost straight back (its demand grows by the boost), while a
// band that fits keeps it. While one band is limited the rest come up, and once the limiting stops
// all of them stay up for a moment. The output stays inside the ceiling all the same.

#include "lufsmaxx/MultibandStage.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

namespace {

// Numerical guard, not a tuning: input beyond this (120 dB over the ceiling) is taken as this,
// and not-a-number as silence. Inside the engine real material stays within a few tens of dB of
// the ceiling; the guard keeps the FFT convolution and the gains finite for any float at all.
constexpr float kInputLimit = 1.0e6f;

/** Clamp to +-kInputLimit, not-a-number to 0. */
float guarded (float v) noexcept
{
    if (v >= -kInputLimit && v <= kInputLimit)
        return v;

    return v > 0.0f ? kInputLimit : (v < 0.0f ? -kInputLimit : 0.0f);
}

/** dB -> linear amplitude in double precision, for the repair: it must land the sum on the ceiling
    to well under a millionth, which a float exponential of a float product cannot promise. */
double dbToLinPrecise (float db) noexcept
{
    return std::exp (0.11512925464970229 * static_cast<double> (db));
}

/** Clamp to 0..1, not-a-number to 0. */
float unitRange (float v) noexcept
{
    return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
}

// Rows of the scratch buffer, each maxBlock_ long.
constexpr int kBandRows = kNumBands * kMaxChannels;     // [band][channel]: band samples
constexpr int kDemandRows = kNumBands * kMaxChannels;   // [band][channel]: demand, then gain reduction
constexpr int kLinkedRows = kNumBands;                 // [band]: one channel's bands after the linked gains, later after the blended gains
constexpr int kExtraRows = kNumBands;                  // [band]: demand the repair after linking adds, later the final repair
constexpr int kSumRow = kBandRows + kDemandRows + kLinkedRows + kExtraRows;   // band sum of one channel
constexpr int kPeakRow = kSumRow + 1;                   // its true peak
constexpr int kCeilingRows = kPeakRow + 1;              // [channel]: the ceiling handed to the allocator
constexpr int kIndexRow = kCeilingRows + kMaxChannels;  // selector index, aligned
constexpr int kWeightRow = kIndexRow + 1;               // transient weight, aligned
constexpr int kDriveRow = kWeightRow + 1;               // largest band-sum magnitude, then the drive's gain
constexpr int kNumRows = kDriveRow + 1;

} // namespace

void MultibandStage::prepare (double sampleRate, int numChannels, int maxBlockSize, const MultibandTuning& tuning)
{
    tuning_ = tuning;
    numChannels_ = std::clamp (numChannels, 1, kMaxChannels);
    maxBlock_ = std::max (1, maxBlockSize);

    selector_.prepare (sampleRate, numChannels_, maxBlock_, tuning.family, tuning.selector, tuning.psycho);
    crossover_.prepare (sampleRate, numChannels_, maxBlock_, tuning.crossover);
    transient_.prepare (sampleRate, tuning.link);

    banks_.assign (static_cast<std::size_t> (kNumBands * numChannels_), EnvelopeBank {});
    for (auto& bank : banks_)
        bank.prepare (sampleRate, tuning.family, maxBlock_);

    for (auto& tp : truePeak_)
        tp.prepare (sampleRate, tuning.truePeak);

    drive_.prepare (sampleRate, tuning.punch);

    numCandidates_ = banks_.front().count();

    // Latency. Times below are counted from the input.
    //
    //   Index path. indexOut at time t describes input sample t - Ls (Ls = selector latency).
    //
    //   Band path. Crossover output at time t is input sample t - Lx. The true-peak detector on
    //   the band sum is Lt late, so the bands and the band sum are delayed by Lt to meet it: the
    //   allocator and the linker work on sample t - Lx - Lt - Ld (Ld: the drive's look-ahead; the
    //   bands wait for its boost). The bank's candidates are Le late, so the gain for sample u comes
    //   out at u + P, P = Lx + Lt + Ld + Le.
    //
    //   The index for u must blend the gain for u. If Ls > P the demand waits Ls - P before it
    //   enters the banks, and the gain for u comes out at u + Ls together with its index. If P > Ls
    //   the index waits P - Ls instead. Either way the gain for u is ready at u + max (P, Ls).
    //
    //   The bands (already Lt + Ld late) wait for their gains: Le plus whatever the demand waited.
    //
    //   latency = max (Lx + Lt + Ld + Le, Ls). None of it depends on a control (Ld only on the tuning).
    const int ls = selector_.latency();
    const int lx = crossover_.latency();
    const int lt = truePeak_[0].latency();
    const int ld = drive_.lookahead();
    const int le = banks_.front().latency();
    const int bandPath = lx + lt + ld + le;
    const int demandWait = std::max (0, ls - bandPath);
    const int indexWait = std::max (0, bandPath - ls);

    latency_ = std::max (bandPath, ls);

    indexDelay_.prepare (indexWait);
    weightDelay_.prepare (lx + lt + ld);

    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        sumAlign_[ch].prepare (lt);
        driveCeilingDelay_[ch].prepare (ld);

        for (int b = 0; b < kNumBands; ++b)
        {
            bandAlign_[b][ch].prepare (lt);
            driveBandDelay_[b][ch].prepare (ld);
            demandDelay_[b][ch].prepare (demandWait);
            bandDelay_[b][ch].prepare (demandWait + le);
        }

        ceilingDelay_[ch].prepare (demandWait + le);
    }

    scratch_.assign (static_cast<std::size_t> (kNumRows) * static_cast<std::size_t> (maxBlock_), 0.0f);

    applyControls();
    reset();
}

void MultibandStage::reset()
{
    selector_.reset();
    crossover_.reset();
    transient_.reset();
    drive_.reset();

    for (auto& bank : banks_)
        bank.reset();

    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        truePeak_[ch].reset();
        sumAlign_[ch].reset();
        ceilingDelay_[ch].reset();
        driveCeilingDelay_[ch].reset();

        for (int b = 0; b < kNumBands; ++b)
        {
            bandAlign_[b][ch].reset();
            driveBandDelay_[b][ch].reset();
            demandDelay_[b][ch].reset();
            bandDelay_[b][ch].reset();
        }
    }

    indexDelay_.reset();
    weightDelay_.reset();

    std::fill (std::begin (bandGr_), std::end (bandGr_), 0.0f);
    speed_ = 0.0f;
}

int MultibandStage::latency() const noexcept
{
    return latency_;
}

void MultibandStage::setControls (const Controls& c) noexcept
{
    controls_ = c;
    applyControls();
}

void MultibandStage::applyControls() noexcept
{
    const float indSustain = unitRange (controls_.stereoIndSustain);
    const float indTransient = unitRange (controls_.stereoIndTransient);

    sustainLink_ = 1.0f - indSustain;
    transientLink_ = 1.0f - indTransient;
    truePeakOn_ = controls_.truePeak;

    // Linked channels get the same gain, so the selector judges them as one signal. As soon as
    // either independence opens up, each channel's distortion counts on its own.
    const float below = tuning_.selectorLinkBelow;
    const bool linked = indSustain < below && indTransient < below;

    selector_.setControls (controls_.character, controls_.style, linked);
    drive_.setParams (controls_.punchOn, controls_.punch);
}

float MultibandStage::bandReductionDb (int band) const noexcept
{
    return band >= 0 && band < kNumBands ? bandGr_[band] : 0.0f;
}

float MultibandStage::speed() const noexcept
{
    return speed_;
}

void MultibandStage::process (float* const* io, int numSamples) noexcept
{
    // An unprepared stage has no buffers and leaves the audio alone.
    if (scratch_.empty() || numSamples <= 0)
        return;

    std::fill (std::begin (bandGr_), std::end (bandGr_), 0.0f);
    double indexSum = 0.0;

    for (int done = 0; done < numSamples;)
    {
        const int n = std::min (maxBlock_, numSamples - done);
        processChunk (io, done, n);

        const float* const index = scratch_.data() + static_cast<std::ptrdiff_t> (kIndexRow) * maxBlock_;
        for (int i = 0; i < n; ++i)
            indexSum += static_cast<double> (index[i]);

        done += n;
    }

    const int top = std::max (1, numCandidates_ - 1);
    speed_ = static_cast<float> (indexSum / (static_cast<double> (numSamples) * top));
}

void MultibandStage::processChunk (float* const* io, int offset, int numSamples) noexcept
{
    const int numCh = numChannels_;
    const int n = numSamples;
    const std::ptrdiff_t stride = maxBlock_;
    float* const rows = scratch_.data();

    const auto bandRow = [&] (int b, int ch) { return rows + (b * kMaxChannels + ch) * stride; };
    const auto demandRow = [&] (int b, int ch) { return rows + (kBandRows + b * kMaxChannels + ch) * stride; };
    const auto linkedRow = [&] (int b) { return rows + (kBandRows + kDemandRows + b) * stride; };
    const auto extraRow = [&] (int b) { return rows + (kBandRows + kDemandRows + kLinkedRows + b) * stride; };
    float* const sum = rows + kSumRow * stride;
    float* const peak = rows + kPeakRow * stride;
    const auto ceilingRow = [&] (int ch) { return rows + (kCeilingRows + ch) * stride; };
    const float* ceiling[kMaxChannels] = {};
    float* const index = rows + kIndexRow * stride;
    float* const weight = rows + kWeightRow * stride;

    float* audio[kMaxChannels];
    for (int ch = 0; ch < kMaxChannels; ++ch)
        audio[ch] = io[std::min (ch, numCh - 1)] + offset;

    for (int ch = 0; ch < numCh; ++ch)
        for (int i = 0; i < n; ++i)
            audio[ch][i] = guarded (audio[ch][i]);

    // ---- 1, 2: selector, split ------------------------------------------------------------------------
    selector_.process (audio, n, index);
    indexDelay_.process (index, index, n);

    float* bandChannels[kNumBands][kMaxChannels];
    float* const* bandArgs[kNumBands];
    for (int b = 0; b < kNumBands; ++b)
    {
        for (int ch = 0; ch < kMaxChannels; ++ch)
            bandChannels[b][ch] = bandRow (b, ch);

        bandArgs[b] = bandChannels[b];
    }

    crossover_.process (audio, bandArgs, n);

    // The weight is taken from the input before the output overwrites it.
    transient_.process (audio, numCh, n, weight);
    weightDelay_.process (weight, weight, n);

    // ---- 3, 4: ceiling, drive and allocation ------------------------------------------------------------
    const bool truePeak = truePeakOn_;
    const bool drive = drive_.active();
    float* const driveRow = rows + kDriveRow * stride;

    for (int ch = 0; ch < numCh; ++ch)
    {
        const float* const b0 = bandRow (0, ch);
        const float* const b1 = bandRow (1, ch);
        const float* const b2 = bandRow (2, ch);
        const float* const b3 = bandRow (3, ch);
        for (int i = 0; i < n; ++i)
            sum[i] = b0[i] + b1[i] + b2[i] + b3[i];

        truePeak_[ch].process (sum, peak, n);
        sumAlign_[ch].process (sum, sum, n);

        // The drive listens to the largest band-sum magnitude across the channels.
        if (drive)
            for (int i = 0; i < n; ++i)
                driveRow[i] = ch == 0 ? std::abs (sum[i]) : std::max (driveRow[i], std::abs (sum[i]));

        for (int b = 0; b < kNumBands; ++b)
            bandAlign_[b][ch].process (bandRow (b, ch), bandRow (b, ch), n);

        // The ceiling row is filled with True Peak off too (all 1), so the repair in step 6, which
        // meets it demandWait + Le later, always reads the ceiling its sample was allocated against.
        float* const c = ceilingRow (ch);
        if (truePeak)
        {
            // Bringing the sample s down to |s| / tp brings the waveform around it, peak tp, down
            // to about the ceiling. The detector never reads below |s|, so this is at most 1. A
            // sample of exactly zero has nothing to take down (the allocator leaves it alone).
            for (int i = 0; i < n; ++i)
            {
                const float tp = peak[i];
                const float s = std::abs (sum[i]);
                c[i] = tp > 1.0f && s > 0.0f ? std::min (1.0f, s / tp) : 1.0f;
            }

            ceiling[ch] = c;
        }
        else
        {
            std::fill_n (c, n, 1.0f);
        }
    }

    // The drive's boost for the samples Ld back, as a linear gain shared by all channels. The bands
    // and the ceiling wait Ld to meet it (the ceiling travels as 1 - c, as in step 6).
    if (drive)
    {
        drive_.process (driveRow, driveRow, n);

        for (int i = 0; i < n; ++i)
            driveRow[i] = driveRow[i] > 0.0f ? dbToLin (driveRow[i]) : 1.0f;

        for (int ch = 0; ch < numCh; ++ch)
        {
            float* const c = ceilingRow (ch);
            for (int i = 0; i < n; ++i)
                c[i] = 1.0f - c[i];

            driveCeilingDelay_[ch].process (c, c, n);

            for (int i = 0; i < n; ++i)
                c[i] = 1.0f - c[i];

            for (int b = 0; b < kNumBands; ++b)
            {
                float* const band = bandRow (b, ch);
                driveBandDelay_[b][ch].process (band, band, n);

                for (int i = 0; i < n; ++i)
                    if (driveRow[i] != 1.0f)
                        band[i] *= driveRow[i];
            }
        }
    }

    for (int ch = 0; ch < numCh; ++ch)
    {
        const float* bands[kNumBands];
        float* demand[kNumBands];
        for (int b = 0; b < kNumBands; ++b)
        {
            bands[b] = bandRow (b, ch);
            demand[b] = demandRow (b, ch);
        }

        BandAllocator::process (bands, ceiling[ch], demand, n, tuning_.allocator);
    }

    if (numCh > 1)
    {
        for (int b = 0; b < kNumBands; ++b)
        {
            float* demand[kMaxChannels];
            for (int ch = 0; ch < kMaxChannels; ++ch)
                demand[ch] = demandRow (b, ch);

            StereoLinker::process (demand, numCh, n, sustainLink_, transientLink_, weight);
        }

        // Linking lowers a band by the other channel's demand. In this channel that band may be one
        // that pulled the sum back (the allocator leaves those alone), so the sum can now land
        // outside the ceiling. A second allocation on the bands as the linked gains leave them
        // adds what is missing, on this channel only. Where linking broke nothing it adds nothing,
        // so the channels keep the linked gains wherever they can.
        for (int ch = 0; ch < numCh; ++ch)
        {
            const float* linked[kNumBands];
            float* extra[kNumBands];
            for (int b = 0; b < kNumBands; ++b)
            {
                const float* const band = bandRow (b, ch);
                const float* const d = demandRow (b, ch);
                float* const out = linkedRow (b);
                for (int i = 0; i < n; ++i)
                    out[i] = d[i] > 0.0f ? band[i] * dbToLin (-d[i]) : band[i];

                linked[b] = out;
                extra[b] = extraRow (b);
            }

            BandAllocator::process (linked, ceiling[ch], extra, n, tuning_.allocator);

            for (int b = 0; b < kNumBands; ++b)
            {
                float* const d = demandRow (b, ch);
                const float* const e = extra[b];
                for (int i = 0; i < n; ++i)
                    d[i] += e[i];
            }
        }
    }

    // ---- 5: envelopes and blend ----------------------------------------------------------------------
    for (int b = 0; b < kNumBands; ++b)
    {
        float largest = bandGr_[b];

        for (int ch = 0; ch < numCh; ++ch)
        {
            float* const row = demandRow (b, ch);
            demandDelay_[b][ch].process (row, row, n);

            EnvelopeBank& bank = banks_[static_cast<std::size_t> (b * numCh + ch)];
            bank.process (row, n);
            bank.blend (index, row, n);

            // The row now holds the gain reduction; it becomes the linear gain. Exactly 0 dB is
            // exactly 1, which leaves a band that needs nothing bit-exact.
            for (int i = 0; i < n; ++i)
            {
                const float gr = row[i];
                largest = std::max (largest, gr);
                row[i] = gr > 0.0f ? dbToLin (-gr) : 1.0f;
            }
        }

        bandGr_[b] = largest;
    }

    // ---- 6: delayed bands times their gains, repair, sum ----------------------------------------------
    for (int ch = 0; ch < numCh; ++ch)
    {
        // The ceiling travels as 1 - c, so the zeros a delay starts with read as ceiling 1.
        float* const c = ceilingRow (ch);
        for (int i = 0; i < n; ++i)
            c[i] = 1.0f - c[i];

        ceilingDelay_[ch].process (c, c, n);

        for (int i = 0; i < n; ++i)
            c[i] = 1.0f - c[i];

        const float* products[kNumBands];
        float* extra[kNumBands];
        for (int b = 0; b < kNumBands; ++b)
        {
            float* const band = bandRow (b, ch);
            bandDelay_[b][ch].process (band, band, n);

            const float* const g = demandRow (b, ch);
            float* const p = linkedRow (b);
            for (int i = 0; i < n; ++i)
                p[i] = band[i] * g[i];

            products[b] = p;
            extra[b] = extraRow (b);
        }

        // How much of the repair to apply: 1 the whole repaired gain, 0 none (the pass is skipped).
        const double amount = static_cast<double> (unitRange (tuning_.repairOvershoot));
        const bool repair = amount > 0.0;

        if (repair)
            BandAllocator::process (products, c, extra, n, tuning_.allocator);

        // The allocator solved the repair in double precision, and the sum is formed in double too
        // and rounded once, so at amount 1 the output meets the ceiling to float rounding.
        float* const out = audio[ch];

        for (int i = 0; i < n; ++i)
        {
            double total = 0.0;

            for (int b = 0; b < kNumBands; ++b)
            {
                double v = static_cast<double> (products[b][i]);
                const float e = repair ? extra[b][i] : 0.0f;

                if (e > 0.0f)
                {
                    // Amount 1 takes the repaired gain as it is, bit for bit. Below 1 the gain
                    // stays at least 1 - amount, so its logarithm is finite.
                    float repairDb = e;
                    if (amount == 1.0)
                    {
                        v *= dbToLinPrecise (-e);
                    }
                    else
                    {
                        const double g = 1.0 + amount * (dbToLinPrecise (-e) - 1.0);
                        v *= g;
                        repairDb = static_cast<float> (-20.0 * std::log10 (g));
                    }

                    bandGr_[b] = std::max (bandGr_[b], repairDb - linToDb (demandRow (b, ch)[i]));
                }

                total += v;
            }

            out[i] = static_cast<float> (total);
        }
    }
}

} // namespace lufsmaxx
