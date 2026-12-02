#pragma once

#include <vector>

namespace lufsmaxx {

/** 4x up- and down-sampling of one channel through two cascaded 2x half-band stages.

        base rate --[stage 1]--> 2x --[stage 2]--> 4x   (upsample)
        4x --[stage 2]--> 2x --[stage 1]--> base rate   (downsample)

    Every stage is a linear-phase Kaiser-windowed sinc with its cutoff at a quarter of the
    stage's own (higher) sample rate. Such a half-band filter has a centre tap, taps at odd
    distances from it, and zeros everywhere else, so only the non-zero taps are stored and only
    one of each symmetric pair is multiplied. The centre tap is set to exactly half the stage
    gain and the other taps are scaled to add up to the other half: DC then passes with exactly
    the stage gain and its image is cancelled completely.

    Up-sampling stages have a gain of 2, which makes up for the inserted zeros, so signal
    levels are the same at every rate. Down-sampling stages have a gain of 1.

    The two directions are independent streams: a clipper calls upsample(), works on the 4x
    signal, and calls downsample(). Both work sample by sample internally, so the output does
    not depend on how the signal is cut into blocks. Neither allocates. */
class Oversampler4x
{
public:
    /** taps1: length of the outer stage (base <-> 2x). taps2: length of the inner stage
        (2x <-> 4x). Both odd and at least 3 (an even length is raised to the next odd one).
        attenuationDb: stopband attenuation the Kaiser windows are designed for.
        maxBlockSize: largest n normally passed to upsample() / downsample(), in base-rate
        samples; larger calls still work, they are handled in pieces. Allocates. */
    void prepare (int taps1, int taps2, double attenuationDb, int maxBlockSize);

    /** Clears the filter memories (silence in the past). */
    void reset();

    /** Delay of upsample() followed by downsample(), in base-rate samples. The filter delays
        alone do not always add up to a whole base-rate sample; when they do not, the down path
        waits two more samples at the 4x rate (done as one sample at the 2x rate between its two
        stages, which is the same thing), so this is always a whole number. */
    int latency() const;

    /** Reads n samples, writes 4 n. The buffers must not overlap. */
    void upsample (const float* in, float* out4x, int n) noexcept;

    /** Reads 4 n samples, writes n. The buffers must not overlap. */
    void downsample (const float* in4x, float* out, int n) noexcept;

    /** Gain of upsample() followed directly by downsample() for a sine of `hz` at a base
        sample rate of `fs` (linear, 1 = unchanged). Includes what little folds back from the
        images. That round trip is exactly a linear-phase filter with this magnitude and a
        delay of latency(). */
    double roundTripMagnitude (double hz, double fs) const;

private:
    /** The newest `size` samples of a stream, always readable as one contiguous run.
        Every sample is written twice, `size` apart, so the run never wraps. */
    class History
    {
    public:
        void prepare (int size);
        void reset() noexcept;

        void push (float x) noexcept
        {
            pos_ = (pos_ + 1 == size_) ? 0 : pos_ + 1;
            float* data = buffer_.data();
            data[pos_] = x;
            data[pos_ + size_] = x;
        }

        /** p[0] is the newest sample, p[-1] the one before it, ... down to p[-(size - 1)]. */
        const float* newest() const noexcept { return buffer_.data() + pos_ + size_; }

    private:
        std::vector<float> buffer_;     // 2 * size_
        int size_ = 0;
        int pos_ = 0;
    };

    /** The non-zero taps of one half-band low-pass with unity gain at DC. */
    struct Halfband
    {
        void design (int taps, double beta);
        /** Zero-phase response at theta radians per sample of the filter's own rate. */
        double amplitude (double theta) const noexcept;

        std::vector<float> side;    // one of each symmetric pair of side taps, outermost first
        float centre = 0.0f;
        int delay = 0;              // (taps - 1) / 2, in samples at the filter's own rate
        int span = 0;               // side taps reach back over this many low-rate samples (2 * side.size())
    };

    /** 2x interpolator: one sample in, two out. */
    struct Interpolator
    {
        void prepare (const Halfband& filter);
        void reset() noexcept;
        void process (const float* in, float* out, int n) noexcept;

        std::vector<float> side;    // pair taps, scaled by the stage gain
        float centre = 0.0f;
        int span = 0;
        int centreDelay = 0;        // in input samples
        int sideSlot = 0;           // which of the two output samples the side taps produce
        History input;
    };

    /** 2x decimator: two samples in, one out. */
    struct Decimator
    {
        void prepare (const Halfband& filter, int extraDelay);
        void reset() noexcept;
        void process (const float* in, float* out, int n) noexcept;

        std::vector<float> side;
        float centre = 0.0f;
        int span = 0;
        bool sideUsesOdd = false;   // side taps read the odd input samples, the centre tap the even ones (or the reverse)
        int sideDelay = 0;          // in output samples
        int centreDelay = 0;        // in output samples
        History even, odd;          // input split into its even and odd samples
    };

    Halfband stage1_, stage2_;
    Interpolator up1_, up2_;
    Decimator down2_, down1_;
    std::vector<float> between_;    // 2x-rate signal between the two stages
    int maxBlock_ = 0;
    int latency_ = 0;
};

} // namespace lufsmaxx
