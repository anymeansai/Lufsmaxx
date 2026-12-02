#pragma once

#include <cstring>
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
    signal, and calls downsample(). Every output sample is the same sum, in the same order,
    over the same input samples wherever the block boundaries fall, so the output does not
    depend on how the signal is cut into blocks. Neither call allocates. */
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
    /** The recent past of a stream, kept as one contiguous run so that the filter loops read
        straight through memory. A block of new samples is appended behind the past in one go;
        when the buffer is full, the part of the past that the filters still read is moved back
        to the front. Appending whole blocks, instead of pushing sample by sample between the
        filter sums, keeps single-sample writes away from the wide reads that follow them
        (measured: about three times faster). Where the run sits in the buffer has no
        influence on the values that are read. */
    class History
    {
    public:
        /** past: how many samples before a newly appended block must stay readable.
            maxAppend: the largest block append() will be asked for. */
        void prepare (int past, int maxAppend);
        void reset() noexcept;

        /** Makes room for n more samples (0 <= n <= maxAppend) and returns where the caller
            must write them: p[0 .. n-1]. p[-1] is the sample before them, and so on back to
            p[-past]. */
        float* append (int n) noexcept
        {
            float* data = buffer_.data();
            if (end_ + n > capacity_)
            {
                std::memmove (data, data + (end_ - past_), static_cast<size_t> (past_) * sizeof (float));
                end_ = past_;
            }
            float* p = data + end_;
            end_ += n;
            return p;
        }

    private:
        std::vector<float> buffer_;     // capacity_
        int past_ = 0;
        int end_ = 0;                   // one past the newest sample
        int capacity_ = 0;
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
        /** maxInput: the largest n process() will be asked for. */
        void prepare (const Halfband& filter, int maxInput);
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
        /** extraDelay: input samples to wait before filtering. maxOutput: the largest n
            process() will be asked for. */
        void prepare (const Halfband& filter, int extraDelay, int maxOutput);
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
