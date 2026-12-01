// PLACEHOLDER ENGINE.
// Gain -> hard clip at the ceiling -> Output, no look-ahead. It exists so that the plug-in and the
// tools can be built and tested before the real stages are wired in. The integration step replaces
// this file; the public interface in Limiter.h stays as it is.

#include "lufsmaxx/Limiter.h"

#include <algorithm>
#include <cmath>

#include "lufsmaxx/Tuning.h"

namespace lufsmaxx {

struct Limiter::Impl
{
    Tuning tuning;
    MeterFrame meters;
    double sampleRate = 48000.0;
    int numChannels = 2;
    float gain = 1.0f, output = 1.0f, smooth = 1.0f;
    bool primed = false;
};

Limiter::Limiter() : impl_ (std::make_unique<Impl>()) {}
Limiter::~Limiter() = default;

void Limiter::setTuning (const Tuning& tuning) { impl_->tuning = tuning; }
const Tuning& Limiter::tuning() const noexcept { return impl_->tuning; }

void Limiter::prepare (double sampleRate, int numChannels, int)
{
    impl_->sampleRate = sampleRate;
    impl_->numChannels = std::clamp (numChannels, 1, kMaxChannels);
    impl_->smooth = onePoleCoeff (impl_->tuning.gainSmoothSec, sampleRate);
    reset();
}

void Limiter::reset()
{
    impl_->primed = false;
    impl_->meters = {};
}

int Limiter::latencySamples() const noexcept { return 0; }

void Limiter::process (float* const* io, int numSamples, const Settings& s) noexcept
{
    auto& m = *impl_;
    const float gainTarget = dbToLin (std::clamp (s.gainDb, 0.0f, 20.0f));
    const float outTarget = dbToLin (std::clamp (s.outputDb, -20.0f, 0.0f));
    if (! m.primed) { m.gain = gainTarget; m.output = outTarget; m.primed = true; }

    m.meters = {};
    if (s.bypass)
        return;

    float gain = m.gain, output = m.output;
    for (int ch = 0; ch < m.numChannels; ++ch)
    {
        gain = m.gain; output = m.output;
        float inPeak = 0.0f, outPeak = 0.0f, maxGr = 0.0f;
        float* x = io[ch];
        for (int i = 0; i < numSamples; ++i)
        {
            gain += m.smooth * (gainTarget - gain);
            output += m.smooth * (outTarget - output);
            const float v = x[i] * gain;
            const float a = std::abs (v);
            inPeak = std::max (inPeak, a);
            const float y = std::clamp (v, -1.0f, 1.0f);
            if (a > 1.0f) maxGr = std::max (maxGr, linToDb (a));
            const float out = s.delta ? (y - v) / gain : y * output;
            outPeak = std::max (outPeak, std::abs (out));
            x[i] = out;
        }
        m.meters.inputPeak[ch] = inPeak;
        m.meters.outputPeak[ch] = outPeak;
        m.meters.catchReductionDb = std::max (m.meters.catchReductionDb, maxGr);
    }
    m.meters.totalReductionDb = m.meters.catchReductionDb;
    m.gain = gain;
    m.output = output;
}

const MeterFrame& Limiter::meters() const noexcept { return impl_->meters; }

} // namespace lufsmaxx
