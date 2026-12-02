#pragma once

#include "lufsmaxx/Settings.h"
#include "lufsmaxx/util/Math.h"

namespace lufsmaxx {

struct DcTuning
{
    float timeConstantSec = 0.2f;   ///< -3 dB at 1/(2*pi*tau) Hz

    template <class V> void visit (V&& v) { v ("timeConstantSec", timeConstantSec); }
};

/** First-order DC blocker: y = x - s, s += a * (x - s), state in double precision. No latency. */
class DcBlocker
{
public:
    void prepare (double sampleRate, int numChannels, const DcTuning& tuning)
    {
        a_ = tuning.timeConstantSec > 0.0f ? 1.0 - std::exp (-1.0 / (static_cast<double> (tuning.timeConstantSec) * sampleRate)) : 1.0;
        numCh_ = std::min (numChannels, kMaxChannels);
        reset();
    }
    void reset() noexcept { s_[0] = s_[1] = 0.0; }
    void process (float* const* io, int numSamples) noexcept
    {
        for (int ch = 0; ch < numCh_; ++ch)
        {
            double s = s_[ch];
            float* x = io[ch];
            for (int i = 0; i < numSamples; ++i)
            {
                s += a_ * (static_cast<double> (x[i]) - s);
                x[i] = static_cast<float> (static_cast<double> (x[i]) - s);
            }
            s_[ch] = std::abs (s) < 1e-30 ? 0.0 : s;
        }
    }

    /** The same filter with the subtraction weighted per sample: y = x - weight[n] * s. The state is
        updated exactly as in process(), so the blocker can run all the time and be faded in and out
        without a step: weight 1 is process(), weight 0 passes x unchanged. */
    void process (float* const* io, int numSamples, const float* weight) noexcept
    {
        for (int ch = 0; ch < numCh_; ++ch)
        {
            double s = s_[ch];
            float* x = io[ch];
            for (int i = 0; i < numSamples; ++i)
            {
                s += a_ * (static_cast<double> (x[i]) - s);
                x[i] = static_cast<float> (static_cast<double> (x[i]) - static_cast<double> (weight[i]) * s);
            }
            s_[ch] = std::abs (s) < 1e-30 ? 0.0 : s;
        }
    }

private:
    double a_ = 1.0;
    double s_[kMaxChannels] = { 0.0, 0.0 };
    int numCh_ = 2;
};

} // namespace lufsmaxx
