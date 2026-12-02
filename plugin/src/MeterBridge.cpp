#include "MeterBridge.h"

#include <algorithm>
#include <cmath>

//==============================================================================
// Loudness meter switch.
//
// LUFSMAXX_HAS_LOUDNESS_METER is set by plugin/CMakeLists.txt: 1 once the DSP library contains the
// lufsmaxx::LoudnessMeter implementation, 0 while it only has the header. LoudnessAdapter below is
// the only code in the plug-in that touches lufsmaxx::LoudnessMeter, so that is all there is to
// switch.
#ifndef LUFSMAXX_HAS_LOUDNESS_METER
 #define LUFSMAXX_HAS_LOUDNESS_METER 0
#endif

#if LUFSMAXX_HAS_LOUDNESS_METER
 #include "lufsmaxx/Loudness.h"
#endif

struct MeterBridge::LoudnessAdapter
{
   #if LUFSMAXX_HAS_LOUDNESS_METER
    static constexpr bool available = true;

    void prepare (double sampleRate, int numChannels)               { meter.prepare (sampleRate, numChannels); }
    void reset()                                                    { meter.reset(); }
    void process (const float* const* x, int numSamples) noexcept   { meter.process (x, numSamples); }

    Loudness read() const noexcept
    {
        Loudness l;
        l.momentaryLufs  = meter.momentaryLufs();
        l.shortTermLufs  = meter.shortTermLufs();
        l.integratedLufs = meter.integratedLufs();
        l.maxTruePeakDb  = meter.maxTruePeakDb();
        return l;
    }

    lufsmaxx::LoudnessMeter meter;
   #else
    static constexpr bool available = false;

    void prepare (double, int) {}
    void reset() {}
    void process (const float* const*, int) noexcept {}
    Loudness read() const noexcept                                  { return {}; }
   #endif
};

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
MeterBridge::MeterBridge() : loudness (std::make_unique<LoudnessAdapter>()) {}
MeterBridge::~MeterBridge() = default;

void MeterBridge::prepare (double sampleRate, int numChannels)
{
    const auto rate = sampleRate > 0.0 ? sampleRate : 48000.0;

    sliceLength = std::max (1, (int) std::lround (rate / historyPointsPerSecondTarget));
    historyRate.store ((float) (rate / (double) sliceLength), relaxed);

    loudness->prepare (rate, std::clamp (numChannels, 1, lufsmaxx::kMaxChannels));
    loudness->reset();
    loudnessResetRequested.store (false, relaxed);
    publishLoudness();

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
        loudness->reset();

    loudness->process (finalOutput, numSamples);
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
    const auto reading = loudness->read();

    momentary.store (reading.momentaryLufs, relaxed);
    shortTerm.store (reading.shortTermLufs, relaxed);
    integrated.store (reading.integratedLufs, relaxed);
    maxTruePeak.store (reading.maxTruePeakDb, relaxed);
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
bool MeterBridge::loudnessAvailable() noexcept
{
    return LoudnessAdapter::available;
}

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
