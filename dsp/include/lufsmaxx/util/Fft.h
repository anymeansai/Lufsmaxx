#pragma once

#include <cstdint>
#include <vector>

namespace lufsmaxx {

/** Real-input FFT for power-of-two sizes N = 16 .. 32768.

    forward():  X[k] = sum_n x[n] e^{-j 2 pi k n / N},  k = 0 .. N/2   (not normalised)
    inverse():  the real signal whose spectrum is X, scaled so that inverse(forward(x)) == x.

    The spectrum is held as two separate arrays (real parts, imaginary parts) of N/2 + 1 values
    each. im[0] and im[N/2] of a forward transform are exactly 0; the inverse ignores them.

    Neither call allocates: all tables and scratch space are sized in prepare(). The scratch
    space is a member, so one instance must not be used from two threads at once.
    Input and output buffers must not overlap. */
class RealFft
{
public:
    static constexpr int kMinSize = 16;
    static constexpr int kMaxSize = 32768;

    /** Builds the tables for transforms of `size` samples. A size that is not a power of two
        is rounded up to the next one, and the result is limited to kMinSize .. kMaxSize;
        size() reports what is in use. Allocates. */
    void prepare (int size);

    /** Transform length N, 0 before prepare(). */
    int size() const;

    /** time: N samples in. re, im: N/2 + 1 values each out. */
    void forward (const float* time, float* re, float* im) noexcept;

    /** re, im: N/2 + 1 values each in. time: N samples out. */
    void inverse (const float* re, const float* im, float* time) noexcept;

private:
    /** Complex FFT of length N/2, in place on split arrays. The result is left in
        bit-reversed order; callers read it through bitrev_. */
    void transformHalf (float* re, float* im) const noexcept;

    int size_ = 0;          // N
    int half_ = 0;          // N/2, the length of the complex transform that does the work
    bool leadingRadix2_ = false;

    std::vector<float> stageTwiddles_;      // per stage, laid out in the order the stages read them
    std::vector<float> foldCos_, foldSin_;  // cos, sin (2 pi k / N), k = 0 .. N/4
    std::vector<int32_t> bitrev_;           // bit-reversed index of k, for k = 0 .. N/2 - 1
    std::vector<float> workRe_, workIm_;    // N/2 each
};

} // namespace lufsmaxx
