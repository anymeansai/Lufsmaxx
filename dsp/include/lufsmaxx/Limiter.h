#pragma once

#include <memory>

#include "lufsmaxx/Settings.h"

namespace lufsmaxx {

struct Tuning;

/** What the meters show for one process() call. */
struct MeterFrame
{
    float inputPeak[kMaxChannels] = { 0, 0 };   ///< linear, after Gain
    float outputPeak[kMaxChannels] = { 0, 0 };  ///< linear, final output
    float bandReductionDb[kNumBands] = { 0, 0, 0, 0 };
    float catchReductionDb = 0;
    float totalReductionDb = 0;     ///< largest overall reduction in the block (input peak against output, without Gain/Output)
    float liftDb = 0;               ///< largest low-level boost in the block
    float speed = 0;                ///< 0 fastest .. 1 slowest
};

/** The LufsMaxx engine. Not thread-safe: prepare/reset/process from one thread at a time. */
class Limiter
{
public:
    Limiter();
    ~Limiter();
    Limiter (const Limiter&) = delete;
    Limiter& operator= (const Limiter&) = delete;

    /** Optional: replace the built-in constants (fittedTuning()). Call before prepare(). */
    void setTuning (const Tuning& tuning);
    const Tuning& tuning() const noexcept;

    /** numChannels 1 or 2. May allocate. */
    void prepare (double sampleRate, int numChannels, int maxBlockSize);
    void reset();

    /** Total delay in samples. Fixed for a given sample rate; independent of settings. */
    int latencySamples() const noexcept;

    /** In place. Any numSamples >= 0; calls longer than maxBlockSize are processed in pieces. Real-time safe. */
    void process (float* const* io, int numSamples, const Settings& settings) noexcept;

    const MeterFrame& meters() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lufsmaxx
