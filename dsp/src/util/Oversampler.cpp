#include "lufsmaxx/util/Oversampler.h"

#include <algorithm>
#include <cmath>

#include "lufsmaxx/util/Math.h"
#include "lufsmaxx/util/Window.h"

// Half-band filters in polyphase form
// -----------------------------------
// A half-band filter h of odd length, centre index c, is non-zero only at c and at odd
// distances from c. Written out for the two directions (v is the stream at the higher rate):
//
//   interpolate:  v[q] = sum_k h[k] z[q - k],  z = input with a zero after every sample
//   decimate:     y[m] = sum_k h[k] v[2 m - k]
//
// In both, the centre tap only ever meets every other high-rate sample and the side taps only
// ever meet the samples in between. So each direction splits into two cheap parts that run
// at the lower rate: a plain delay (centre tap) and a symmetric FIR over the side taps.
// Which of the two high-rate samples belongs to which part depends on whether c is odd or
// even; prepare() works that out once.

namespace lufsmaxx {

namespace {

constexpr double kHalfbandCutoff = 0.25;    // quarter of the stage's sample rate, by definition of half-band
constexpr float kInterpolationGain = 2.0f;  // makes up for the zeros a 2x interpolator inserts
constexpr int kMinTaps = 3;

/** sum_t taps[t] * (rising[t] + falling[-t]) for t = 0 .. pairs - 1: a symmetric FIR with one
    multiply per pair of taps. Four running sums instead of one keep the additions independent
    of each other, which is both faster and something a compiler can turn into SIMD code. The
    order of the additions is fixed, so the result for a given input is always the same. */
inline float symmetricDot (const float* taps, const float* rising, const float* falling, int pairs) noexcept
{
    float sum0 = 0.0f, sum1 = 0.0f, sum2 = 0.0f, sum3 = 0.0f;
    int t = 0;
    for (; t + 4 <= pairs; t += 4)
    {
        sum0 += taps[t]     * (rising[t]     + falling[-t]);
        sum1 += taps[t + 1] * (rising[t + 1] + falling[-t - 1]);
        sum2 += taps[t + 2] * (rising[t + 2] + falling[-t - 2]);
        sum3 += taps[t + 3] * (rising[t + 3] + falling[-t - 3]);
    }
    for (; t < pairs; ++t)
        sum0 += taps[t] * (rising[t] + falling[-t]);

    return (sum0 + sum1) + (sum2 + sum3);
}

int oddAtLeast (int taps) noexcept { return std::max (kMinTaps, taps | 1); }

} // namespace

//==============================================================================
void Oversampler4x::History::prepare (int size)
{
    size_ = std::max (1, size);
    buffer_.assign (static_cast<size_t> (2 * size_), 0.0f);
    pos_ = 0;
}

void Oversampler4x::History::reset() noexcept
{
    std::fill (buffer_.begin(), buffer_.end(), 0.0f);
    pos_ = 0;
}

//==============================================================================
void Oversampler4x::Halfband::design (int taps, double beta)
{
    std::vector<float> h (static_cast<size_t> (taps));
    designLowpassKaiser (h.data(), taps, kHalfbandCutoff, beta);

    delay = (taps - 1) / 2;

    // Side taps sit at odd distances from the centre. Keep the first half of them (the second
    // half is its mirror image), starting from the outermost one.
    const int outermost = (delay % 2 != 0) ? 0 : 1;
    side.clear();
    for (int k = outermost; k < delay; k += 2)
        side.push_back (h[static_cast<size_t> (k)]);
    span = 2 * static_cast<int> (side.size());

    // Centre exactly 1/2, both halves of the side taps together exactly the other 1/2.
    double pairSum = 0.0;
    for (float v : side)
        pairSum += 2.0 * static_cast<double> (v);
    const double scale = (pairSum != 0.0) ? 0.5 / pairSum : 0.0;
    for (float& v : side)
        v = static_cast<float> (static_cast<double> (v) * scale);
    centre = 0.5f;
}

double Oversampler4x::Halfband::amplitude (double theta) const noexcept
{
    // Distance of side[0] from the centre; each following tap is two samples closer.
    const int outermostDistance = (delay % 2 != 0) ? delay : delay - 1;
    double sum = static_cast<double> (centre);
    for (size_t t = 0; t < side.size(); ++t)
        sum += 2.0 * static_cast<double> (side[t]) * std::cos (theta * (outermostDistance - 2 * static_cast<int> (t)));
    return sum;
}

//==============================================================================
void Oversampler4x::Interpolator::prepare (const Halfband& filter)
{
    side = filter.side;
    for (float& v : side)
        v *= kInterpolationGain;
    centre = filter.centre * kInterpolationGain;
    span = filter.span;

    // Output sample 2m + slot. With an odd filter delay the centre tap lands on the odd output
    // samples and the side taps on the even ones; with an even delay it is the other way round.
    sideSlot = (filter.delay % 2 != 0) ? 0 : 1;
    centreDelay = filter.delay / 2;

    input.prepare (std::max (span, centreDelay + 1));
}

void Oversampler4x::Interpolator::reset() noexcept { input.reset(); }

void Oversampler4x::Interpolator::process (const float* in, float* out, int n) noexcept
{
    const float* taps = side.data();
    const int pairs = span / 2;
    const int centreSlot = 1 - sideSlot;

    for (int m = 0; m < n; ++m)
    {
        input.push (in[m]);
        const float* newest = input.newest();
        out[2 * m + sideSlot] = symmetricDot (taps, newest - (span - 1), newest, pairs);
        out[2 * m + centreSlot] = centre * newest[-centreDelay];
    }
}

//==============================================================================
void Oversampler4x::Decimator::prepare (const Halfband& filter, int extraDelay)
{
    side = filter.side;
    centre = filter.centre;
    span = filter.span;

    // y[m] = sum_k h[k] v[2m - extraDelay - k]. The centre tap reads v[2m - centreLag]; the
    // newest side tap reads v[2m - sideLag]. An even lag is an even input sample, an odd lag
    // the odd input sample of an earlier pair.
    const int centreLag = extraDelay + filter.delay;
    const int sideLag = extraDelay + ((filter.delay % 2 != 0) ? 0 : 1);
    sideUsesOdd = (sideLag % 2) != 0;
    sideDelay = (sideLag + 1) / 2;
    centreDelay = (centreLag + 1) / 2;

    const int size = std::max (span + sideDelay, centreDelay + 1);
    even.prepare (size);
    odd.prepare (size);
}

void Oversampler4x::Decimator::reset() noexcept
{
    even.reset();
    odd.reset();
}

void Oversampler4x::Decimator::process (const float* in, float* out, int n) noexcept
{
    const float* taps = side.data();
    const int pairs = span / 2;
    const History& sideStream = sideUsesOdd ? odd : even;
    const History& centreStream = sideUsesOdd ? even : odd;

    for (int m = 0; m < n; ++m)
    {
        even.push (in[2 * m]);
        odd.push (in[2 * m + 1]);
        const float* newest = sideStream.newest() - sideDelay;
        out[m] = centre * centreStream.newest()[-centreDelay]
               + symmetricDot (taps, newest - (span - 1), newest, pairs);
    }
}

//==============================================================================
void Oversampler4x::prepare (int taps1, int taps2, double attenuationDb, int maxBlockSize)
{
    const double beta = kaiserBetaForAttenuation (attenuationDb);
    stage1_.design (oddAtLeast (taps1), beta);
    stage2_.design (oddAtLeast (taps2), beta);

    // Up and down together delay by 4 d1 + 2 d2 samples at the 4x rate (d = filter delay at the
    // filter's own rate). That is a whole base-rate sample only when d2 is even. When d2 is
    // odd, the outer decimator reads its input one 2x-rate sample late.
    const int extraDelay2x = stage2_.delay % 2;

    up1_.prepare (stage1_);
    up2_.prepare (stage2_);
    down2_.prepare (stage2_, 0);
    down1_.prepare (stage1_, extraDelay2x);

    latency_ = stage1_.delay + (stage2_.delay + extraDelay2x) / 2;

    maxBlock_ = std::max (1, maxBlockSize);
    between_.assign (static_cast<size_t> (2 * maxBlock_), 0.0f);
}

void Oversampler4x::reset()
{
    up1_.reset();
    up2_.reset();
    down2_.reset();
    down1_.reset();
}

int Oversampler4x::latency() const { return latency_; }

void Oversampler4x::upsample (const float* in, float* out4x, int n) noexcept
{
    if (maxBlock_ <= 0)     // not prepared: silence rather than undefined output
    {
        std::fill (out4x, out4x + 4 * std::max (n, 0), 0.0f);
        return;
    }

    while (n > 0)
    {
        const int count = std::min (n, maxBlock_);
        up1_.process (in, between_.data(), count);
        up2_.process (between_.data(), out4x, 2 * count);
        in += count;
        out4x += 4 * count;
        n -= count;
    }
}

void Oversampler4x::downsample (const float* in4x, float* out, int n) noexcept
{
    if (maxBlock_ <= 0)
    {
        std::fill (out, out + std::max (n, 0), 0.0f);
        return;
    }

    while (n > 0)
    {
        const int count = std::min (n, maxBlock_);
        down2_.process (in4x, between_.data(), 2 * count);
        down1_.process (between_.data(), out, count);
        in4x += 4 * count;
        out += count;
        n -= count;
    }
}

double Oversampler4x::roundTripMagnitude (double hz, double fs) const
{
    if (! (fs > 0.0))
        return 0.0;

    // Inserting three zeros per sample puts copies of the spectrum around fs, 2 fs and 3 fs;
    // keeping every fourth sample folds those four places back onto each other. Both filter
    // passes weight each place by the same real amplitude and delay it by the same whole
    // number of samples, so the four contributions simply add, each as a square.
    const double omega = 2.0 * kPiD * hz / fs;
    double sum = 0.0;
    for (int image = 0; image < 4; ++image)
    {
        const double theta = (omega + 2.0 * kPiD * image) / 4.0;    // radians per 4x-rate sample
        const double a = stage1_.amplitude (2.0 * theta) * stage2_.amplitude (theta);
        sum += a * a;
    }
    return sum;
}

} // namespace lufsmaxx
