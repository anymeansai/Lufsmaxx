#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "lufsmaxx/Limiter.h"

/** Carries meter data from the audio thread to the editor without locks.

    Three things cross over:

    1. The engine's lufsmaxx::MeterFrame. Peaks and reductions are held (largest value wins)
       until the editor collects them, so a short peak is never missed between two repaints.
    2. Output loudness: momentary, short-term and integrated LUFS and the maximum true peak,
       measured on the final output.
    3. A history for a scrolling display: one point per 10 ms of audio, kept for the last
       ~20 seconds whether or not an editor is open.

    Threads: prepare(), resetLevels() and push() belong to the audio side (the processor calls
    them; never two at once). Everything under "UI side" may be called from the message thread at
    any time, also while audio is running or being re-prepared. Nothing here allocates, locks or
    waits after construction.

    No JUCE dependency, on purpose.
*/
class MeterBridge
{
public:
    MeterBridge();
    ~MeterBridge();

    MeterBridge (const MeterBridge&) = delete;
    MeterBridge& operator= (const MeterBridge&) = delete;

    //==============================================================================
    // Audio side

    /** Call before processing starts or when the sample rate or channel count changes.
        Restarts the loudness measurement. Not real-time safe. */
    void prepare (double sampleRate, int numChannels);

    /** Drops held peaks and the partly filled history point. Keeps the loudness measurement
        and the history already written. Real-time safe. */
    void resetLevels() noexcept;

    /** Call once per engine.process() call, with the engine's meter frame and the final output
        (the same `numSamples` the engine just produced, one pointer per prepared channel).
        Real-time safe. */
    void push (const lufsmaxx::MeterFrame& frame, const float* const* finalOutput, int numSamples) noexcept;

    //==============================================================================
    // UI side: levels

    /** Collects the meter frame: for every field the largest value since the previous call
        (`speed` is the most recent value). Returns false and leaves `dest` untouched if no audio
        was processed in between, for example while the host is stopped; let the meters fall
        back on their own in that case.

        Collecting clears the held values, so call this from ONE place, such as the editor's
        timer, and hand the result to the components that draw it. */
    bool readFrame (lufsmaxx::MeterFrame& dest) noexcept;

    //==============================================================================
    // UI side: loudness

    /** Value reported for "nothing measured" (digital silence, or just after a reset). */
    static constexpr float silenceLufs = -100.0f;

    struct Loudness
    {
        float momentaryLufs  = silenceLufs;   ///< 400 ms window
        float shortTermLufs  = silenceLufs;   ///< 3 s window
        float integratedLufs = silenceLufs;   ///< gated, since the last reset
        float maxTruePeakDb  = silenceLufs;   ///< dBTP, since the last reset
    };

    /** False while the DSP library's loudness meter is not built in (see MeterBridge.cpp):
        readLoudness() then always reports silence, and the editor should show "--". */
    static bool loudnessAvailable() noexcept;

    Loudness readLoudness() const noexcept;

    /** Asks the audio thread to restart the loudness measurement (integrated loudness and
        maximum true peak). The readings show silence straight away; the meter itself restarts
        with the next audio block. */
    void requestLoudnessReset() noexcept;

    //==============================================================================
    // UI side: history for a scrolling display

    struct HistoryPoint
    {
        float inputPeak   = 0.0f;   ///< linear, after Gain, largest channel
        float outputPeak  = 0.0f;   ///< linear, final output, largest channel
        float reductionDb = 0.0f;   ///< largest total gain reduction, dB (>= 0)
        float liftDb      = 0.0f;   ///< largest low-level boost, dB (>= 0)
    };

    /** How many points one second of audio produces (100 at the usual sample rates). */
    float historyPointsPerSecond() const noexcept;

    /** The most points readHistory() can reach back. */
    static constexpr int maxHistoryPoints = 2032;

    /** A read position for readHistory(). With `pointsBack` = 0 the first read returns only
        points produced from now on; a larger value starts that many points in the past, which
        fills a display at once when the editor opens. Points from before the plug-in started
        are zero. */
    std::uint32_t historyPosition (int pointsBack = 0) const noexcept;

    /** Copies the points produced since `position` into `dest`, oldest first, at most
        `maxPoints`, and moves `position` past them. Returns how many were copied. Each reader
        keeps its own position, so several components can read independently. A reader that
        fell further behind than maxHistoryPoints skips ahead and loses the oldest points. */
    int readHistory (std::uint32_t& position, HistoryPoint* dest, int maxPoints) const noexcept;

private:
    //==============================================================================
    enum Field : std::size_t
    {
        inputPeak0, inputPeak1,
        outputPeak0, outputPeak1,
        bandReduction0, bandReduction1, bandReduction2, bandReduction3,
        catchReduction, totalReduction, lift, speed,
        numFields
    };

    static_assert (lufsmaxx::kMaxChannels == 2 && lufsmaxx::kNumBands == 4,
                   "MeterBridge::Field mirrors lufsmaxx::MeterFrame; update both together");

    static constexpr std::uint32_t historyCapacity = 2048;   // power of two
    static constexpr std::uint32_t historyGuard = 16;        // points the reader stays clear of the writer
    static_assert (maxHistoryPoints == (int) (historyCapacity - historyGuard));

    struct HistorySlot
    {
        std::atomic<float> inputPeak { 0.0f }, outputPeak { 0.0f }, reductionDb { 0.0f }, liftDb { 0.0f };
    };

    void writeHistoryPoint (const HistoryPoint&) noexcept;
    void publishLoudness() noexcept;

    // Held meter frame: audio thread raises, UI thread collects.
    std::array<std::atomic<float>, numFields> held {};
    std::atomic<std::uint32_t> blocksPushed { 0 };
    std::uint32_t blocksCollected = 0;                 // UI thread only

    // Loudness: audio thread writes, UI thread reads.
    struct LoudnessAdapter;
    std::unique_ptr<LoudnessAdapter> loudness;         // audio thread only
    std::atomic<float> momentary { silenceLufs }, shortTerm { silenceLufs },
                       integrated { silenceLufs }, maxTruePeak { silenceLufs };
    std::atomic<bool> loudnessResetRequested { false };

    // History: audio thread writes slots and then the count; readers validate against the count.
    std::array<HistorySlot, historyCapacity> history;
    std::atomic<std::uint32_t> historyWritten { 0 };
    std::atomic<float> historyRate { 100.0f };

    // Audio thread only.
    int sliceLength = 480;          // samples per history point
    int samplesInSlice = 0;
    HistoryPoint slice;
};
