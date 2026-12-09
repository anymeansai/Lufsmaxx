#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

/** Unity-gain Hann-weighted moving average over the last L samples (L odd):

        y[n] = sum_{m=0}^{L-1} w[m] * x[n-m],   w[m] = (1 - cos (2*pi*(m+0.5)/L)) / L

    The weights are symmetric and positive and sum to 1, so a constant passes unchanged and the
    output lags the input by delay() = (L-1)/2 samples. L = 1 is the identity.

    Cost is constant per sample, whatever L is. Writing the cosine as the real part of a rotating
    phasor splits the sum in two parts that can each be updated from the previous sample:

        S[n] = sum x[n-m]                 = S[n-1] + (x[n] - x[n-L])
        C[n] = sum x[n-m] * e^(j*theta*m) = e^(j*theta) * C[n-1] + (x[n] - x[n-L]),   theta = 2*pi/L
        y[n] = (S[n] - Re (e^(j*theta/2) * C[n])) / L

    Sums that are only ever updated keep their rounding errors for ever. So a second pair of sums is
    built from nothing out of the incoming samples alone, and every L samples, when it holds exactly
    the current window, it replaces the live pair and starts again. The schedule depends only on the
    number of samples since reset(), which keeps the output independent of the block size. No state
    is older than 2L samples: the error stays at double-precision level relative to the recent signal,
    the sums return to exact zero after silence, and a NaN or Inf in the input is gone 2L samples later.

    Two properties of the exact sum are enforced on the rounded one: the output never takes a sign
    that no sample in the window has (non-negative input gives non-negative output, an all-zero
    window gives exactly zero), and magnitudes below 1e-30 are returned as zero.

    Single channel. prepare() allocates; reset(), push() and process() do not.
    A default-constructed object has L = 1. */
class HannSmoother
{
public:
    /** Sets the window length (L >= 1, odd; an even value is raised to the next odd one) and resets
        with fill 0. May allocate. */
    void prepare (int length)
    {
        length_ = std::max (1, length) | 1;

        const std::size_t slots = length_ > 1 ? static_cast<std::size_t> (length_) : 0;
        ring_.assign (slots, 0.0f);

        const double theta = 2.0 * kPiD / static_cast<double> (length_);
        stepRe_ = std::cos (theta);
        stepIm_ = std::sin (theta);
        halfRe_ = std::cos (0.5 * theta);
        halfIm_ = std::sin (0.5 * theta);
        norm_ = 1.0 / static_cast<double> (length_);

        reset();
    }

    /** Forgets the past and behaves as if every earlier input had been `fill`. */
    void reset (float fill = 0.0f) noexcept
    {
        std::fill (ring_.begin(), ring_.end(), fill);

        state_ = State {};
        state_.positives = fill > 0.0f ? length_ : 0;
        state_.negatives = fill < 0.0f ? length_ : 0;

        // A window full of one value: the plain sum is L * fill, and the rotated sum cancels because
        // the phasor goes round exactly once.
        state_.sum = static_cast<double> (length_) * static_cast<double> (fill);
    }

    float push (float x) noexcept
    {
        if (length_ == 1)
            return x;

        return advance (state_, ring_.data(), x);
    }

    /** out[i] = push (in[i]). in and out may be the same buffer. */
    void process (const float* in, float* out, int n) noexcept
    {
        if (length_ == 1)
        {
            if (in != out && n > 0)
                std::memmove (out, in, static_cast<std::size_t> (n) * sizeof (float));

            return;
        }

        // Working on a local copy lets the compiler keep the sums in registers for the whole block.
        State s = state_;
        float* const ring = ring_.data();

        for (int i = 0; i < n; ++i)
            out[i] = advance (s, ring, in[i]);

        state_ = s;
    }

    int length() const noexcept { return length_; }

    /** Group delay in samples: (L-1)/2. */
    int delay() const noexcept { return (length_ - 1) / 2; }

private:
    struct State
    {
        int pos = 0;            ///< next write position, which is also samples since reset() modulo L
        int positives = 0;      ///< samples > 0 in the window
        int negatives = 0;      ///< samples < 0 in the window
        double sum = 0.0;       ///< S, live
        double re = 0.0;        ///< C, live
        double im = 0.0;
        double nextSum = 0.0;   ///< S and C being rebuilt for the next take-over
        double nextRe = 0.0;
        double nextIm = 0.0;
    };

    /** One sample, L > 1. push() and process() both come through here, so they cannot disagree. */
    float advance (State& s, float* ring, float x) const noexcept
    {
        const float old = ring[s.pos];
        ring[s.pos] = x;

        s.positives += static_cast<int> (x > 0.0f) - static_cast<int> (old > 0.0f);
        s.negatives += static_cast<int> (x < 0.0f) - static_cast<int> (old < 0.0f);

        const double in = static_cast<double> (x);
        const double change = in - static_cast<double> (old);

        // Live sums: the new sample enters, the one from L samples ago leaves.
        s.sum += change;
        const double re = change + (stepRe_ * s.re - stepIm_ * s.im);
        s.im = stepRe_ * s.im + stepIm_ * s.re;
        s.re = re;

        // Replacement sums: only what has arrived since they were cleared.
        s.nextSum += in;
        const double nextRe = in + (stepRe_ * s.nextRe - stepIm_ * s.nextIm);
        s.nextIm = stepRe_ * s.nextIm + stepIm_ * s.nextRe;
        s.nextRe = nextRe;

        if (++s.pos == length_)
        {
            // The replacement now covers exactly the window. It carries L samples of rounding at
            // most, the live sums up to 2L, so it takes over.
            s.pos = 0;
            s.sum = s.nextSum;
            s.re = s.nextRe;
            s.im = s.nextIm;
            s.nextSum = 0.0;
            s.nextRe = 0.0;
            s.nextIm = 0.0;
        }

        double y = (s.sum - (halfRe_ * s.re - halfIm_ * s.im)) * norm_;

        // A weighted mean with positive weights cannot be negative without a negative sample in the
        // window, or positive without a positive one. Anything else is rounding residue.
        if ((y < 0.0 && s.negatives == 0) || (y > 0.0 && s.positives == 0))
            y = 0.0;

        const float out = static_cast<float> (y);
        return std::abs (out) < kFlushBelow ? 0.0f : out;
    }

    /** Outputs smaller than this are returned as exact zero, so nothing downstream sees denormals. */
    static constexpr float kFlushBelow = 1.0e-30f;

    std::vector<float> ring_;   ///< the last L inputs
    State state_;
    int length_ = 1;

    double stepRe_ = 1.0;       ///< e^(j*theta)
    double stepIm_ = 0.0;
    double halfRe_ = 1.0;       ///< e^(j*theta/2)
    double halfIm_ = 0.0;
    double norm_ = 1.0;         ///< 1/L
};

} // namespace lufsmaxx
