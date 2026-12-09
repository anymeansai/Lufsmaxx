#include "lufsmaxx/util/Fft.h"

#include <algorithm>
#include <cmath>

#include "lufsmaxx/util/Math.h"

// How the transform is built
// --------------------------
// A real signal of N samples is packed into N/2 complex numbers z[n] = x[2n] + j x[2n+1].
// One complex FFT of length N/2 then holds the spectra of the even and of the odd samples,
// mixed together; a last pass ("fold") separates them and combines them into X[0 .. N/2].
// The inverse runs the same steps backwards.
//
// The complex FFT is decimation-in-frequency: the first stages work on long contiguous runs
// with per-stage twiddle tables that are read front to back, which is what lets a compiler
// turn the inner loops into SIMD code. Real and imaginary parts live in separate arrays for
// the same reason. Its output comes out in bit-reversed order; instead of sorting it, the
// fold pass (forward) and the final copy (inverse) read it through an index table.

#if defined(_MSC_VER)
 #define LUFSMAXX_RESTRICT __restrict
#else
 #define LUFSMAXX_RESTRICT __restrict__
#endif

namespace lufsmaxx {

namespace {

/** One radix-2 stage over the whole array: lo and hi are its two halves.
    twRe/twIm[j] = e^{-j 2 pi j / (2 count)}. */
inline void radix2Pass (float* LUFSMAXX_RESTRICT loRe, float* LUFSMAXX_RESTRICT hiRe,
                        float* LUFSMAXX_RESTRICT loIm, float* LUFSMAXX_RESTRICT hiIm,
                        const float* LUFSMAXX_RESTRICT twRe, const float* LUFSMAXX_RESTRICT twIm,
                        int count) noexcept
{
    for (int j = 0; j < count; ++j)
    {
        const float ar = loRe[j], ai = loIm[j];
        const float br = hiRe[j], bi = hiIm[j];
        const float dr = ar - br, di = ai - bi;
        loRe[j] = ar + br;
        loIm[j] = ai + bi;
        hiRe[j] = dr * twRe[j] - di * twIm[j];
        hiIm[j] = dr * twIm[j] + di * twRe[j];
    }
}

/** One block of a radix-4 stage (two radix-2 stages merged, which saves a pass over the data
    and a third of the multiplies). The block is four runs of `quarter` values; tw holds six
    runs of the same length: re and im of w^j, of w^2j and of w^3j, w = e^{-j 2 pi / (4 quarter)}. */
inline void radix4Block (float* LUFSMAXX_RESTRICT re0, float* LUFSMAXX_RESTRICT re1,
                         float* LUFSMAXX_RESTRICT re2, float* LUFSMAXX_RESTRICT re3,
                         float* LUFSMAXX_RESTRICT im0, float* LUFSMAXX_RESTRICT im1,
                         float* LUFSMAXX_RESTRICT im2, float* LUFSMAXX_RESTRICT im3,
                         const float* LUFSMAXX_RESTRICT tw, int quarter) noexcept
{
    const float* w1r = tw;
    const float* w1i = tw + quarter;
    const float* w2r = tw + 2 * quarter;
    const float* w2i = tw + 3 * quarter;
    const float* w3r = tw + 4 * quarter;
    const float* w3i = tw + 5 * quarter;

    for (int j = 0; j < quarter; ++j)
    {
        const float ar = re0[j], ai = im0[j];
        const float br = re1[j], bi = im1[j];
        const float cr = re2[j], ci = im2[j];
        const float dr = re3[j], di = im3[j];

        const float sumAcR = ar + cr, sumAcI = ai + ci;
        const float difAcR = ar - cr, difAcI = ai - ci;
        const float sumBdR = br + dr, sumBdI = bi + di;
        const float difBdR = br - dr, difBdI = bi - di;

        re0[j] = sumAcR + sumBdR;
        im0[j] = sumAcI + sumBdI;

        const float evenR = sumAcR - sumBdR, evenI = sumAcI - sumBdI;   // times w^2j
        re1[j] = evenR * w2r[j] - evenI * w2i[j];
        im1[j] = evenR * w2i[j] + evenI * w2r[j];

        const float oddAR = difAcR + difBdI, oddAI = difAcI - difBdR;   // (a - c) - j (b - d), times w^j
        re2[j] = oddAR * w1r[j] - oddAI * w1i[j];
        im2[j] = oddAR * w1i[j] + oddAI * w1r[j];

        const float oddBR = difAcR - difBdI, oddBI = difAcI + difBdR;   // (a - c) + j (b - d), times w^3j
        re3[j] = oddBR * w3r[j] - oddBI * w3i[j];
        im3[j] = oddBR * w3i[j] + oddBI * w3r[j];
    }
}

/** The last radix-4 stage: blocks of four neighbours, where every twiddle is 1. */
inline void radix4Final (float* LUFSMAXX_RESTRICT re, float* LUFSMAXX_RESTRICT im, int length) noexcept
{
    for (int o = 0; o < length; o += 4)
    {
        const float ar = re[o],     ai = im[o];
        const float br = re[o + 1], bi = im[o + 1];
        const float cr = re[o + 2], ci = im[o + 2];
        const float dr = re[o + 3], di = im[o + 3];

        const float sumAcR = ar + cr, sumAcI = ai + ci;
        const float difAcR = ar - cr, difAcI = ai - ci;
        const float sumBdR = br + dr, sumBdI = bi + di;
        const float difBdR = br - dr, difBdI = bi - di;

        re[o]     = sumAcR + sumBdR;  im[o]     = sumAcI + sumBdI;
        re[o + 1] = sumAcR - sumBdR;  im[o + 1] = sumAcI - sumBdI;
        re[o + 2] = difAcR + difBdI;  im[o + 2] = difAcI - difBdR;
        re[o + 3] = difAcR - difBdI;  im[o + 3] = difAcI + difBdR;
    }
}

} // namespace

void RealFft::prepare (int size)
{
    size_ = std::clamp (nextPow2 (std::max (size, 1)), kMinSize, kMaxSize);
    half_ = size_ / 2;

    int log2Half = 0;
    while ((1 << log2Half) < half_)
        ++log2Half;

    // Radix-4 stages take two bits each. An odd bit count leaves one radix-2 stage, which
    // goes first: there it is one long run instead of many two-sample blocks.
    leadingRadix2_ = (log2Half % 2) != 0;

    const double twoPi = 2.0 * kPiD;

    stageTwiddles_.clear();
    stageTwiddles_.reserve (static_cast<size_t> (2 * half_));
    int length = half_;
    if (leadingRadix2_)
    {
        const int count = length / 2;
        for (int j = 0; j < count; ++j)
            stageTwiddles_.push_back (static_cast<float> (std::cos (twoPi * j / length)));
        for (int j = 0; j < count; ++j)
            stageTwiddles_.push_back (static_cast<float> (-std::sin (twoPi * j / length)));
        length = count;
    }
    for (; length > 4; length /= 4)
    {
        const int quarter = length / 4;
        for (int power = 1; power <= 3; ++power)
        {
            for (int j = 0; j < quarter; ++j)
                stageTwiddles_.push_back (static_cast<float> (std::cos (twoPi * power * j / length)));
            for (int j = 0; j < quarter; ++j)
                stageTwiddles_.push_back (static_cast<float> (-std::sin (twoPi * power * j / length)));
        }
    }

    const int quarterSize = half_ / 2;
    foldCos_.resize (static_cast<size_t> (quarterSize + 1));
    foldSin_.resize (static_cast<size_t> (quarterSize + 1));
    for (int k = 0; k <= quarterSize; ++k)
    {
        foldCos_[static_cast<size_t> (k)] = static_cast<float> (std::cos (twoPi * k / size_));
        foldSin_[static_cast<size_t> (k)] = static_cast<float> (std::sin (twoPi * k / size_));
    }

    bitrev_.resize (static_cast<size_t> (half_));
    for (int k = 0; k < half_; ++k)
    {
        int r = 0;
        for (int bit = 0; bit < log2Half; ++bit)
            if ((k >> bit) & 1)
                r |= 1 << (log2Half - 1 - bit);
        bitrev_[static_cast<size_t> (k)] = r;
    }

    workRe_.assign (static_cast<size_t> (half_), 0.0f);
    workIm_.assign (static_cast<size_t> (half_), 0.0f);
}

int RealFft::size() const { return size_; }

void RealFft::transformHalf (float* re, float* im) const noexcept
{
    const float* tw = stageTwiddles_.data();
    int length = half_;

    if (leadingRadix2_)
    {
        const int count = length / 2;
        radix2Pass (re, re + count, im, im + count, tw, tw + count, count);
        tw += 2 * count;
        length = count;
    }

    for (; length > 4; length /= 4)
    {
        const int quarter = length / 4;
        for (int o = 0; o < half_; o += length)
            radix4Block (re + o, re + o + quarter, re + o + 2 * quarter, re + o + 3 * quarter,
                         im + o, im + o + quarter, im + o + 2 * quarter, im + o + 3 * quarter,
                         tw, quarter);
        tw += 6 * quarter;
    }

    radix4Final (re, im, half_);
}

void RealFft::forward (const float* time, float* re, float* im) noexcept
{
    if (size_ == 0)
        return;

    const int m = half_;
    float* LUFSMAXX_RESTRICT zr = workRe_.data();
    float* LUFSMAXX_RESTRICT zi = workIm_.data();

    for (int n = 0; n < m; ++n)
    {
        zr[n] = time[2 * n];
        zi[n] = time[2 * n + 1];
    }

    transformHalf (zr, zi);

    // Fold. With Z the transform of z, E and O the spectra of the even and odd samples:
    //   E[k] = (Z[k] + conj Z[m-k]) / 2,   O[k] = -j (Z[k] - conj Z[m-k]) / 2,
    //   X[k] = E[k] + e^{-j 2 pi k / N} O[k].
    // Bins k and m-k use the same four inputs, so they are produced together.
    const int32_t* rev = bitrev_.data();
    const float* c = foldCos_.data();
    const float* s = foldSin_.data();
    const float halfScale = 0.5f;

    {
        const float ar = zr[0], ai = zi[0];
        re[0] = ar + ai;  im[0] = 0.0f;
        re[m] = ar - ai;  im[m] = 0.0f;
    }
    for (int k = 1; k < m / 2; ++k)
    {
        const int ia = rev[k], ib = rev[m - k];
        const float ar = zr[ia], ai = zi[ia];
        const float br = zr[ib], bi = zi[ib];

        const float sr = halfScale * (ar + br), si = halfScale * (ai - bi);
        const float dr = halfScale * (ar - br), di = halfScale * (ai + bi);
        const float tr = c[k] * di - s[k] * dr;
        const float ti = c[k] * dr + s[k] * di;

        re[k] = sr + tr;      im[k] = si - ti;
        re[m - k] = sr - tr;  im[m - k] = -si - ti;
    }
    {
        // k = m/2 pairs with itself; Z[m/2] sits at bit-reversed index 1.
        re[m / 2] = zr[1];
        im[m / 2] = -zi[1];
    }
}

void RealFft::inverse (const float* re, const float* im, float* time) noexcept
{
    if (size_ == 0)
        return;

    const int m = half_;
    float* LUFSMAXX_RESTRICT zr = workRe_.data();
    float* LUFSMAXX_RESTRICT zi = workIm_.data();

    // Unfold: rebuild Z[k] = E[k] + j O[k] from X, the fold of forward() run backwards.
    // The 1/2 of the unfold and the 1/m of the inverse transform are applied here in one go.
    const float* c = foldCos_.data();
    const float* s = foldSin_.data();
    const float scale = 1.0f / static_cast<float> (size_);

    zr[0] = scale * (re[0] + re[m]);
    zi[0] = scale * (re[0] - re[m]);
    for (int k = 1; k < m / 2; ++k)
    {
        const float ar = re[k], ai = im[k];
        const float br = re[m - k], bi = im[m - k];

        const float sr = scale * (ar + br), si = scale * (ai - bi);
        const float dr = scale * (ar - br), di = scale * (ai + bi);
        const float ur = s[k] * dr + c[k] * di;
        const float ui = c[k] * dr - s[k] * di;

        zr[k] = sr - ur;      zi[k] = si + ui;
        zr[m - k] = sr + ur;  zi[m - k] = ui - si;
    }
    zr[m / 2] = 2.0f * scale * re[m / 2];
    zi[m / 2] = -2.0f * scale * im[m / 2];

    // A forward transform with the real and imaginary arrays swapped is an inverse transform
    // (again with the two swapped), so the same kernel serves both directions.
    transformHalf (zi, zr);

    const int32_t* rev = bitrev_.data();
    for (int n = 0; n < m; ++n)
    {
        const int i = rev[n];
        time[2 * n] = zr[i];
        time[2 * n + 1] = zi[i];
    }
}

} // namespace lufsmaxx

#undef LUFSMAXX_RESTRICT
