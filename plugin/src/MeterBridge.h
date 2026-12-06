#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "lufsmaxx/Limiter.h"
#include "lufsmaxx/Loudness.h"

/** Carries meter data from the audio thread to the editor without locks.

    Four things cross over:

    1. The engine's lufsmaxx::MeterFrame. Peaks and reductions are held (largest value wins)
       until the editor collects them, so a short peak is never missed between two repaints.
    2. Output loudness: momentary, short-term and integrated LUFS and the maximum true peak,
       measured on the final output with lufsmaxx::LoudnessMeter.
    3. A history for a scrolling display: one point per 10 ms of audio, kept for the last
       ~20 seconds whether or not an editor is open.
    4. Two audio taps for a spectrum display (single producer, any number of readers): the mono
       sum of the input after Gain and of the final output, at the host sample rate.

    Threads: prepare(), resetLevels() and push() belong to the audio side (the processor calls
    them; never two at once). Everything under "UI side" may be called from the message thread at
    any time, also while audio is running or being re-prepared. Nothing here allocates, locks or
    waits after construction.

    No JUCE dependency, on purpose.
*/
class MeterBridge
{
public:
    MeterBridge() = default;

    MeterBridge (const MeterBridge&) = delete;
    MeterBridge& operator= (const MeterBridge&) = delete;

    //==============================================================================
    // Audio side

    /** Call before processing starts and whenever the sample rate or channel count may have
        changed. The loudness measurement restarts only if one of the two really changed: hosts
        prepare a plug-in again for many reasons (a new buffer size, a transport restart), and
        that must not wipe an integrated reading. Not real-time safe. */
    void prepare (double sampleRate, int numChannels);

    /** Drops held peaks and the partly filled history point. Keeps the loudness measurement
        and the history already written. Real-time safe. */
    void resetLevels() noexcept;

    /** Call once per engine.process() call, with the engine's meter frame and the final output
        (the same `numSamples` the engine just produced, one pointer per prepared channel).
        Also feeds the output tap. Real-time safe. */
    void push (const lufsmaxx::MeterFrame& frame, const float* const* finalOutput, int numSamples) noexcept;

    /** Feeds the input tap: call just before engine.process() with the block the engine is about
        to receive (one pointer per prepared channel) and the linear Gain it will apply.
        Real-time safe. */
    void pushInput (const float* const* input, int numSamples, float gain) noexcept;

    /** Restarts the loudness measurement (integrated loudness and maximum true peak) right now,
        from the audio thread. Used for the automatic reset when playback starts. Real-time safe. */
    void resetLoudness() noexcept;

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

    /** The latest readings. A field equal to silenceLufs means "nothing to show": draw "--". */
    Loudness readLoudness() const noexcept;

    /** Asks the audio thread to restart the loudness measurement (integrated loudness and
        maximum true peak). The readings show silence straight away; the meter itself restarts
        with the next audio block. */
    void requestLoudnessReset() noexcept;

    /** Counts the loudness restarts done so far, manual and automatic. The editor can compare it
        with the value it saw last to notice an automatic reset (to flash a label, say). */
    std::uint32_t loudnessResetCount() const noexcept;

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

    /** One local maximum of `reductionDb` in a run of history points. */
    struct ReductionPeak
    {
        int index = -1;              ///< into the array that was searched; -1 = none found
        float reductionDb = 0.0f;
    };

    struct ReductionPeaks
    {
        ReductionPeak deepest;       ///< the largest peak
        ReductionPeak lightest;      ///< the smallest peak that is still at least minReductionDb
        int numPeaks = 0;            ///< how many peaks the run held
    };

    /** Finds the peaks of gain reduction in `points` (oldest first, as readHistory() delivers
        them) and returns the deepest and the lightest one, for labels on a history display.

        A peak is a local maximum of reductionDb of at least `minReductionDb` that stands out by
        `minProminenceDb` against the lowest reduction on either side of it (hysteresis, so the
        ripple of sustained limiting is not a peak). A peak still rising at the end of the run, or
        already falling at its start, is not counted: it is completed in a later or earlier run.
        Pure function: no state, any thread. */
    static ReductionPeaks findReductionPeaks (const HistoryPoint* points,
                                              int numPoints,
                                              float minReductionDb = 0.1f,
                                              float minProminenceDb = 0.5f) noexcept;

    /** Same search, but writes every peak found (oldest first) into `dest`, at most `maxPeaks`.
        Returns how many were written. */
    static int listReductionPeaks (const HistoryPoint* points,
                                   int numPoints,
                                   ReductionPeak* dest,
                                   int maxPeaks,
                                   float minReductionDb = 0.1f,
                                   float minProminenceDb = 0.5f) noexcept;

    //==============================================================================
    // UI side: audio taps for a spectrum display

    enum class Tap
    {
        input,    ///< mono sum ((L + R) / 2) of the input, multiplied by Gain: what the limiter is driven with
        output    ///< mono sum of the final output (after Output); it lags the input tap by the plug-in latency
    };

    /** Samples each tap keeps. Enough for an 8192-point FFT at 192 kHz with room to spare. */
    static constexpr int tapCapacity = 32768;

    /** The most a reader can reach back; the rest is kept clear of the writer. */
    static constexpr int maxTapSamples = tapCapacity - 4096;

    /** Sample rate of the taps (the host rate), or 0 before the first prepare(). */
    float sampleRate() const noexcept;

    /** Copies the most recent `numSamples` of a tap into `dest`, oldest first. Returns how many
        were copied: fewer than asked (possibly 0) only right after the plug-in started or when
        more than maxTapSamples are asked for. The samples do not change while the host is
        stopped and sends no audio; compare tapSamplesWritten() to notice that.

        Intended use: on a 30-60 Hz timer, copy the last FFT-size samples and run the FFT on the
        message thread. Any number of readers. */
    int readLatest (Tap tap, float* dest, int numSamples) const noexcept;

    /** Total samples written to a tap so far (wraps around at 2^32). */
    std::uint32_t tapSamplesWritten (Tap tap) const noexcept;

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

    struct SampleTap
    {
        std::array<std::atomic<float>, (std::size_t) tapCapacity> samples {};
        std::atomic<std::uint32_t> written { 0 };
    };

    static_assert ((tapCapacity & (tapCapacity - 1)) == 0, "tapCapacity must be a power of two");

    void writeTap (SampleTap&, const float* const* channels, int numSamples, float gain) noexcept;
    const SampleTap& tapFor (Tap tap) const noexcept    { return tap == Tap::input ? inputTap : outputTap; }

    // Held meter frame: audio thread raises, UI thread collects.
    std::array<std::atomic<float>, numFields> held {};
    std::atomic<std::uint32_t> blocksPushed { 0 };
    std::uint32_t blocksCollected = 0;                 // UI thread only

    // Loudness: audio thread measures and publishes, UI thread reads the published values.
    lufsmaxx::LoudnessMeter loudnessMeter;             // audio thread only
    std::atomic<float> momentary { silenceLufs }, shortTerm { silenceLufs },
                       integrated { silenceLufs }, maxTruePeak { silenceLufs };
    std::atomic<bool> loudnessResetRequested { false };
    std::atomic<std::uint32_t> loudnessResets { 0 };

    // History: audio thread writes slots and then the count; readers validate against the count.
    std::array<HistorySlot, historyCapacity> history;
    std::atomic<std::uint32_t> historyWritten { 0 };
    std::atomic<float> historyRate { 100.0f };

    // Spectrum taps: audio thread writes samples and then the count.
    SampleTap inputTap, outputTap;
    std::atomic<float> tapRate { 0.0f };

    // Audio thread only.
    double preparedRate = 0.0;      // what the loudness meter was last prepared with (0 = never)
    int preparedChannels = 0;
    int sliceLength = 480;          // samples per history point
    int samplesInSlice = 0;
    HistoryPoint slice;
};
