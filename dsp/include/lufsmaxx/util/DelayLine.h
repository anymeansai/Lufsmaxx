#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

namespace lufsmaxx {

/** Integer delay: the output is a bit-exact copy of the input, D samples late.
    The first D outputs after reset() are zero. D = 0 passes the input straight through.

    Single channel. prepare() allocates; reset(), push() and process() do not.
    A default-constructed object has D = 0. */
class DelayLine
{
public:
    /** Sets the delay (D >= 0; negative values are treated as 0) and clears it. May allocate. */
    void prepare (int delaySamples)
    {
        delay_ = std::max (0, delaySamples);
        ring_.assign (static_cast<std::size_t> (delay_), 0.0f);
        pos_ = 0;
    }

    void reset() noexcept
    {
        std::fill (ring_.begin(), ring_.end(), 0.0f);
        pos_ = 0;
    }

    /** Returns the sample pushed D calls ago. */
    float push (float x) noexcept
    {
        if (delay_ == 0)
            return x;

        // The ring holds exactly D samples, so the slot about to be overwritten is the one that is due.
        float& slot = ring_[static_cast<std::size_t> (pos_)];
        const float out = slot;
        slot = x;

        if (++pos_ == delay_)
            pos_ = 0;

        return out;
    }

    /** in and out may be the same buffer. */
    void process (const float* in, float* out, int n) noexcept
    {
        if (n <= 0)
            return;

        if (delay_ == 0)
        {
            if (in != out)
                std::memmove (out, in, static_cast<std::size_t> (n) * sizeof (float));

            return;
        }

        float* const ring = ring_.data();
        int pos = pos_;

        for (int i = 0; i < n; ++i)
        {
            const float x = in[i];      // read before writing: out may be the same sample
            out[i] = ring[pos];
            ring[pos] = x;

            if (++pos == delay_)
                pos = 0;
        }

        pos_ = pos;
    }

    int delay() const noexcept { return delay_; }

private:
    std::vector<float> ring_;   ///< the last D inputs
    int delay_ = 0;
    int pos_ = 0;               ///< oldest sample, and where the next one goes
};

} // namespace lufsmaxx
