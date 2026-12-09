#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

/** Maximum of the last L input samples, the current one included. No latency.

    Only samples that can still become the maximum are kept: a sample that is not larger than a newer
    one can never win again, because the newer one stays in the window longer. What is left is a
    queue whose values fall strictly from the oldest entry (front) to the newest (back), so the front
    is always the answer. Every sample is stored once and removed once, which makes the cost per
    sample constant on average.

    A single push can still have a long run to remove (a slow decay followed by a new peak). After a
    few steps the search switches to bisection, so the worst case per sample is a handful of steps
    plus log2(L) and never a spike of L operations on the audio thread.

    Single channel. prepare() allocates; reset(), push() and process() do not.
    A default-constructed object has L = 1 and passes its input through. */
class SlidingMax
{
public:
    /** Sizes the window (L >= 1; smaller values are treated as 1) and resets with fill 0. May allocate. */
    void prepare (int windowLength)
    {
        length_ = std::max (1, windowLength);
        const int capacity = length_ > 1 ? nextPow2 (length_) : 0;
        queue_.assign (static_cast<std::size_t> (capacity), Entry {});
        mask_ = capacity > 0 ? capacity - 1 : 0;
        reset();
    }

    /** Forgets the past. Until L samples have arrived, the missing ones count as `fill`. */
    void reset (float fill = 0.0f) noexcept
    {
        state_ = State {};

        if (length_ > 1)
        {
            // The whole imagined past is one value, so its newest sample stands for all of it.
            // It sits one slot behind the first real sample and leaves the window like any other.
            queue_[0] = Entry { fill, length_ - 1 };
            state_.count = 1;
        }
    }

    /** Returns the maximum of the last L inputs including x. */
    float push (float x) noexcept
    {
        if (length_ == 1)
            return x;

        return advance (state_, queue_.data(), mask_, length_, x);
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

        // Working on local copies keeps the queue indices in registers for the whole block.
        State s = state_;
        Entry* const q = queue_.data();
        const int mask = mask_;
        const int length = length_;

        for (int i = 0; i < n; ++i)
            out[i] = advance (s, q, mask, length, in[i]);

        state_ = s;
    }

    int length() const noexcept { return length_; }

private:
    struct Entry
    {
        float value = 0.0f;
        int slot = 0;       ///< arrival index modulo L
    };

    struct State
    {
        int head = 0;       ///< ring index of the oldest entry
        int count = 0;
        int slot = 0;       ///< slot the next sample gets
    };

    /** Entries removed one by one before bisection takes over. Small, because the common case is short. */
    static constexpr int kLinearProbes = 8;

    /** One sample, L > 1. push() and process() both come through here, so they cannot disagree. */
    static float advance (State& s, Entry* q, int mask, int length, float x) noexcept
    {
        // Slots are handed out round-robin over L, so the front has left the window exactly when
        // its slot comes up again. Doing this first keeps the queue within L entries.
        if (q[s.head].slot == s.slot)
        {
            s.head = (s.head + 1) & mask;
            --s.count;
        }

        // Entries that x reaches or exceeds are finished. Usually that is none or a few at the back.
        int keep = s.count;
        int probesLeft = kLinearProbes;

        while (keep > 0 && q[(s.head + keep - 1) & mask].value <= x)
        {
            --keep;

            if (--probesLeft == 0)
            {
                // A long run: values fall from front to back, so bisect for the first one x reaches.
                int lo = 0;

                while (lo < keep)
                {
                    const int mid = lo + (keep - lo) / 2;

                    if (q[(s.head + mid) & mask].value <= x)
                        keep = mid;
                    else
                        lo = mid + 1;
                }

                break;
            }
        }

        q[(s.head + keep) & mask] = Entry { x, s.slot };
        s.count = keep + 1;

        if (++s.slot == length)
            s.slot = 0;

        return q[s.head].value;
    }

    std::vector<Entry> queue_;  ///< ring with power-of-two capacity >= L
    State state_;
    int mask_ = 0;
    int length_ = 1;
};

} // namespace lufsmaxx
