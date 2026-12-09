#include "MeterBridge.h"

#include <algorithm>
#include <cmath>

//==============================================================================
namespace
{
    constexpr auto relaxed = std::memory_order_relaxed;

    constexpr double historyPointsPerSecondTarget = 100.0;

    static_assert (std::atomic<float>::is_always_lock_free && std::atomic<std::uint32_t>::is_always_lock_free,
                   "MeterBridge needs lock-free atomics");

    /** Raises `target` to `value` if that is larger. Safe against a concurrent exchange() by the
        reader: a value is never lost, at worst it is kept for one more read. NaN is ignored. */
    void raise (std::atomic<float>& target, float value) noexcept
    {
        auto current = target.load (relaxed);

        while (value > current && ! target.compare_exchange_weak (current, value, relaxed))
        {
        }
    }

    float larger (float a, float b) noexcept    { return b > a ? b : a; }   // keeps `a` if b is NaN
}

//==============================================================================
void MeterBridge::prepare (double sampleRate, int numChannels)
{
    const auto rate = sampleRate > 0.0 ? sampleRate : 48000.0;

    sliceLength = std::max (1, (int) std::lround (rate / historyPointsPerSecondTarget));
    historyRate.store ((float) (rate / (double) sliceLength), relaxed);
    tapRate.store ((float) rate, relaxed);

    const auto channels = std::clamp (numChannels, 1, lufsmaxx::kMaxChannels);

    // Exact comparison on purpose: any change at all means new filter coefficients.
    if (std::abs (rate - preparedRate) > 0.0 || channels != preparedChannels)
    {
        preparedRate = rate;
        preparedChannels = channels;

        loudnessMeter.prepare (rate, channels);   // also resets the measurement
        loudnessResetRequested.store (false, relaxed);
        loudnessResets.fetch_add (1, relaxed);
        publishLoudness();
    }

    resetLevels();
}

void MeterBridge::resetLevels() noexcept
{
    for (auto& value : held)
        value.store (0.0f, relaxed);

    samplesInSlice = 0;
    slice = {};
}

void MeterBridge::push (const lufsmaxx::MeterFrame& frame, const float* const* finalOutput, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;

    // 1. Held frame.
    raise (held[inputPeak0],  frame.inputPeak[0]);
    raise (held[inputPeak1],  frame.inputPeak[1]);
    raise (held[outputPeak0], frame.outputPeak[0]);
    raise (held[outputPeak1], frame.outputPeak[1]);

    for (std::size_t band = 0; band < (std::size_t) lufsmaxx::kNumBands; ++band)
        raise (held[bandReduction0 + band], frame.bandReductionDb[band]);

    raise (held[catchReduction], frame.catchReductionDb);
    raise (held[totalReduction], frame.totalReductionDb);
    raise (held[lift],           frame.liftDb);
    held[speed].store (frame.speed, relaxed);

    blocksPushed.store (blocksPushed.load (relaxed) + 1, std::memory_order_release);

    // 2. Loudness of the final output.
    if (loudnessResetRequested.exchange (false, std::memory_order_acq_rel))
        loudnessMeter.reset();

    writeTap (outputTap, finalOutput, numSamples, 1.0f);

    loudnessMeter.process (finalOutput, numSamples);
    publishLoudness();

    // 3. History: one point per slice of `sliceLength` samples. A block that spans several
    //    slices contributes its values to each of them.
    HistoryPoint block;
    block.inputPeak   = larger (frame.inputPeak[0], frame.inputPeak[1]);
    block.outputPeak  = larger (frame.outputPeak[0], frame.outputPeak[1]);
    block.reductionDb = frame.totalReductionDb;
    block.liftDb      = frame.liftDb;

    slice.inputPeak   = larger (slice.inputPeak, block.inputPeak);
    slice.outputPeak  = larger (slice.outputPeak, block.outputPeak);
    slice.reductionDb = larger (slice.reductionDb, block.reductionDb);
    slice.liftDb      = larger (slice.liftDb, block.liftDb);

    // 64-bit so that a huge block cannot overflow the counter.
    auto pending = (std::int64_t) samplesInSlice + numSamples;

    while (pending >= sliceLength)
    {
        pending -= sliceLength;
        writeHistoryPoint (slice);
        slice = pending > 0 ? block : HistoryPoint();
    }

    samplesInSlice = (int) pending;
}

void MeterBridge::pushInput (const float* const* input, int numSamples, float gain) noexcept
{
    if (numSamples > 0)
        writeTap (inputTap, input, numSamples, gain);
}

void MeterBridge::resetLoudness() noexcept
{
    loudnessResetRequested.store (false, relaxed);
    loudnessMeter.reset();
    loudnessResets.fetch_add (1, relaxed);
    publishLoudness();
}

void MeterBridge::writeTap (SampleTap& tap, const float* const* channels, int numSamples, float gain) noexcept
{
    if (channels == nullptr || numSamples <= 0)
        return;

    const int numChannels = std::clamp (preparedChannels, 1, lufsmaxx::kMaxChannels);
    const auto* first = channels[0];
    const auto* second = numChannels > 1 ? channels[1] : nullptr;

    if (first == nullptr)
        return;

    const float scale = second != nullptr ? 0.5f * gain : gain;
    const auto start = tap.written.load (relaxed);

    // A block longer than the ring only needs its end.
    const int skip = std::max (0, numSamples - tapCapacity);

    for (int i = skip; i < numSamples; ++i)
    {
        const float mono = second != nullptr ? first[i] + second[i] : first[i];
        tap.samples[(start + (std::uint32_t) i) & (std::uint32_t) (tapCapacity - 1)].store (mono * scale, relaxed);
    }

    // Publishing the count after the samples is what makes them visible to readers.
    tap.written.store (start + (std::uint32_t) numSamples, std::memory_order_release);
}

void MeterBridge::writeHistoryPoint (const HistoryPoint& point) noexcept
{
    const auto index = historyWritten.load (relaxed);
    auto& slot = history[index % historyCapacity];

    slot.inputPeak.store (point.inputPeak, relaxed);
    slot.outputPeak.store (point.outputPeak, relaxed);
    slot.reductionDb.store (point.reductionDb, relaxed);
    slot.liftDb.store (point.liftDb, relaxed);

    // Publishing the count after the slot is what makes the slot visible to readers.
    historyWritten.store (index + 1, std::memory_order_release);
}

void MeterBridge::publishLoudness() noexcept
{
    momentary.store (loudnessMeter.momentaryLufs(), relaxed);
    shortTerm.store (loudnessMeter.shortTermLufs(), relaxed);
    integrated.store (loudnessMeter.integratedLufs(), relaxed);
    maxTruePeak.store (loudnessMeter.maxTruePeakDb(), relaxed);
}

//==============================================================================
bool MeterBridge::readFrame (lufsmaxx::MeterFrame& dest) noexcept
{
    const auto pushed = blocksPushed.load (std::memory_order_acquire);

    if (pushed == blocksCollected)
        return false;

    blocksCollected = pushed;

    const auto collect = [this] (std::size_t field) { return held[field].exchange (0.0f, relaxed); };

    dest.inputPeak[0]  = collect (inputPeak0);
    dest.inputPeak[1]  = collect (inputPeak1);
    dest.outputPeak[0] = collect (outputPeak0);
    dest.outputPeak[1] = collect (outputPeak1);

    for (std::size_t band = 0; band < (std::size_t) lufsmaxx::kNumBands; ++band)
        dest.bandReductionDb[band] = collect (bandReduction0 + band);

    dest.catchReductionDb = collect (catchReduction);
    dest.totalReductionDb = collect (totalReduction);
    dest.liftDb           = collect (lift);
    dest.speed            = held[speed].load (relaxed);

    return true;
}

//==============================================================================
MeterBridge::Loudness MeterBridge::readLoudness() const noexcept
{
    Loudness l;
    l.momentaryLufs  = momentary.load (relaxed);
    l.shortTermLufs  = shortTerm.load (relaxed);
    l.integratedLufs = integrated.load (relaxed);
    l.maxTruePeakDb  = maxTruePeak.load (relaxed);
    return l;
}

void MeterBridge::requestLoudnessReset() noexcept
{
    loudnessResetRequested.store (true, std::memory_order_release);

    // Show the reset at once, also when no audio is running. If the audio thread publishes one
    // more old reading in between, the next block corrects it.
    momentary.store (silenceLufs, relaxed);
    shortTerm.store (silenceLufs, relaxed);
    integrated.store (silenceLufs, relaxed);
    maxTruePeak.store (silenceLufs, relaxed);
}

std::uint32_t MeterBridge::loudnessResetCount() const noexcept
{
    return loudnessResets.load (relaxed);
}

//==============================================================================
float MeterBridge::historyPointsPerSecond() const noexcept
{
    return historyRate.load (relaxed);
}

std::uint32_t MeterBridge::historyPosition (int pointsBack) const noexcept
{
    const auto back = (std::uint32_t) std::clamp (pointsBack, 0, maxHistoryPoints);

    // Unsigned arithmetic: positions wrap around together with the counter.
    return historyWritten.load (std::memory_order_acquire) - back;
}

int MeterBridge::readHistory (std::uint32_t& position, HistoryPoint* dest, int maxPoints) const noexcept
{
    if (dest == nullptr || maxPoints <= 0)
        return 0;

    const auto written = historyWritten.load (std::memory_order_acquire);
    auto available = written - position;

    // Too far behind (or a position that was never valid): skip to the oldest point we may read.
    if (available > (std::uint32_t) maxHistoryPoints)
    {
        position = written - (std::uint32_t) maxHistoryPoints;
        available = (std::uint32_t) maxHistoryPoints;
    }

    const auto count = std::min (available, (std::uint32_t) maxPoints);

    for (std::uint32_t i = 0; i < count; ++i)
    {
        const auto& slot = history[(position + i) % historyCapacity];

        dest[i].inputPeak   = slot.inputPeak.load (relaxed);
        dest[i].outputPeak  = slot.outputPeak.load (relaxed);
        dest[i].reductionDb = slot.reductionDb.load (relaxed);
        dest[i].liftDb      = slot.liftDb.load (relaxed);
    }

    // The writer may have lapped us while we copied (only if this thread stalled for longer than
    // the guard covers). Then some of the copied points are newer ones: drop them and resync.
    if (historyWritten.load (std::memory_order_acquire) - position >= historyCapacity)
    {
        position = historyWritten.load (std::memory_order_acquire);
        return 0;
    }

    position += count;
    return (int) count;
}

//==============================================================================
namespace
{
    /** Hysteresis peak search over reductionDb; calls `onPeak (index, value)` for each peak, oldest
        first. It starts out looking for a trough, so a peak that was already falling when the run
        begins is not taken for a new one, and a peak still rising at the end is not reported. */
    template <typename OnPeak>
    void walkReductionPeaks (const MeterBridge::HistoryPoint* points, int numPoints,
                             float minReductionDb, float minProminenceDb, OnPeak&& onPeak) noexcept
    {
        if (points == nullptr || numPoints <= 0)
            return;

        const float prominence = std::max (0.0f, minProminenceDb);

        bool rising = false;
        float trough = points[0].reductionDb;
        int peakIndex = -1;
        float peakValue = 0.0f;

        for (int i = 0; i < numPoints; ++i)
        {
            const float value = points[i].reductionDb;

            if (! std::isfinite (value))
                continue;

            if (rising)
            {
                if (value > peakValue)
                {
                    peakIndex = i;
                    peakValue = value;
                }
                else if (value < peakValue - prominence || value <= 0.0f)
                {
                    // Complete: it rose by `prominence` and has fallen by as much (or to zero).
                    if (peakValue >= minReductionDb && peakValue > 0.0f)
                        onPeak (peakIndex, peakValue);

                    rising = false;
                    trough = value;
                }
            }
            else if (value < trough)
            {
                trough = value;
            }
            else if (value > trough + prominence)
            {
                rising = true;
                peakIndex = i;
                peakValue = value;
            }
        }
    }
}

int MeterBridge::listReductionPeaks (const HistoryPoint* points,
                                     int numPoints,
                                     ReductionPeak* dest,
                                     int maxPeaks,
                                     float minReductionDb,
                                     float minProminenceDb) noexcept
{
    int written = 0;

    walkReductionPeaks (points, numPoints, minReductionDb, minProminenceDb, [&] (int index, float value)
    {
        if (dest != nullptr && written < maxPeaks)
            dest[written++] = { index, value };
    });

    return written;
}

MeterBridge::ReductionPeaks MeterBridge::findReductionPeaks (const HistoryPoint* points,
                                                             int numPoints,
                                                             float minReductionDb,
                                                             float minProminenceDb) noexcept
{
    ReductionPeaks result;

    walkReductionPeaks (points, numPoints, minReductionDb, minProminenceDb, [&result] (int index, float value)
    {
        ++result.numPeaks;

        if (result.deepest.index < 0 || value > result.deepest.reductionDb)
            result.deepest = { index, value };

        if (result.lightest.index < 0 || value < result.lightest.reductionDb)
            result.lightest = { index, value };
    });

    return result;
}

//==============================================================================
float MeterBridge::sampleRate() const noexcept
{
    return tapRate.load (relaxed);
}

std::uint32_t MeterBridge::tapSamplesWritten (Tap tap) const noexcept
{
    return tapFor (tap).written.load (std::memory_order_acquire);
}

int MeterBridge::readLatest (Tap which, float* dest, int numSamples) const noexcept
{
    if (dest == nullptr || numSamples <= 0)
        return 0;

    const auto& tap = tapFor (which);
    const auto written = tap.written.load (std::memory_order_acquire);

    const auto count = std::min ({ (std::uint32_t) numSamples, (std::uint32_t) maxTapSamples, written });
    const auto first = written - count;

    for (std::uint32_t i = 0; i < count; ++i)
        dest[i] = tap.samples[(first + i) & (std::uint32_t) (tapCapacity - 1)].load (relaxed);

    // The writer may have lapped the copy (only if this thread stalled for a long time): then
    // some samples are newer than the rest. Report nothing rather than a torn block.
    if (tap.written.load (std::memory_order_acquire) - first > (std::uint32_t) tapCapacity)
        return 0;

    return (int) count;
}
