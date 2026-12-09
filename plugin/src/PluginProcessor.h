#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include <juce_audio_processors/juce_audio_processors.h>

#include "MeterBridge.h"
#include "Parameters.h"
#include "lufsmaxx/Limiter.h"
#include "lufsmaxx/Settings.h"
#include "presets/PresetManager.h"

namespace activation { class LicenceManager; }
namespace update { struct CheckerHold; }

/** The LufsMaxx audio processor: parameters, state, and the audio callback around the engine.

    What the editor and the licence component use:
    - `apvts`: every parameter (IDs in Parameters.h), for attachments.
    - `meters`: levels, loudness, history and the spectrum taps for the displays (MeterBridge.h).
    - `presetManager`: factory and user presets (presets/PresetManager.h).
    - getLoudnessAutoReset() / setLoudnessAutoReset(): restart the loudness measurement each time
      the host starts playback (saved with the session, on by default).
    - crossoverFrequenciesHz(): the band edges, for drawing the bands on a spectrum.
    - `processingEnabled`: set to false to pass audio through unprocessed.
    - `licence`: the licence activation, or nullptr in builds without it.
    - getEditorLayout() / setEditorLayout(): the editor's view (full or compact) and size, saved
      with the session.
    - `updateChecker`: keeps the update check alive while the plug-in is loaded.
*/
class LufsMaxxProcessor final : public juce::AudioProcessor
{
public:
    LufsMaxxProcessor();
    ~LufsMaxxProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override     { return false; }

    /** The host's bypass switch drives the `bypass` parameter, so bypassing goes through the
        engine's latency-compensated dry path and stays in time with the rest of the session. */
    juce::AudioProcessorParameter* getBypassParameter() const override;

    //==============================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                             { return true; }

    //==============================================================================
    const juce::String getName() const override                 { return JucePlugin_Name; }
    bool acceptsMidi() const override                           { return false; }
    bool producesMidi() const override                          { return false; }
    bool isMidiEffect() const override                          { return false; }
    double getTailLengthSeconds() const override                { return 0.0; }

    /** Programs are the factory presets, so hosts can list and switch them. User presets are
        not programs (hosts read the list once); the editor offers them through `presetManager`.
        getCurrentProgram() is the factory preset chosen last (it is saved with the session). */
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int, const juce::String&) override  {}

    //==============================================================================
    /** State format: XML, root <LufsMaxxState formatVersion="..."> with one <PARAM id value>
        child per parameter (the AudioProcessorValueTreeState layout); the editor size and view, the
        loudness auto-reset option and the current preset are root attributes. See
        PluginProcessor.cpp for the version history. */
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    /** Version written into saved states. Raise it when the meaning of saved data changes and
        add the conversion to setStateInformation(). */
    static constexpr int stateFormatVersion = 3;

    //==============================================================================
    /** All parameters. Use it for attachments; parameter IDs are in Parameters.h. */
    juce::AudioProcessorValueTreeState apvts;

    /** Meter data for the editor. */
    MeterBridge meters;

    /** Factory and user presets; the current preset is saved with the session. */
    presets::PresetManager presetManager { *this };

    /** While on (the default), the audio thread restarts the loudness measurement (integrated
        loudness and maximum true peak) whenever the host transport goes from stopped to playing.
        Saved with the session; not a host parameter. Callable from any thread. */
    bool getLoudnessAutoReset() const noexcept;
    void setLoudnessAutoReset (bool shouldReset) noexcept;

    /** The three crossover frequencies of the band stage, low to high (about 120 Hz, 1.4 kHz and
        6.8 kHz): band b of MeterFrame::bandReductionDb spans edge b-1 to edge b. */
    static std::array<float, lufsmaxx::kNumBands - 1> crossoverFrequenciesHz() noexcept;

    /** While false the engine runs bypassed: audio passes through unprocessed, still delayed by
        the plug-in's latency so nothing shifts in the session. Driven by the licence component.
        May be written from any thread. */
    std::atomic<bool> processingEnabled { true };

    /** Licence activation (activation/LicenceManager.h); it keeps processingEnabled in step.
        nullptr in builds without activation (CMake option LUFSMAXX_ACTIVATION=OFF). */
    std::unique_ptr<activation::LicenceManager> licence;

    /** Keeps the shared update checker (update/UpdateUI.h) from this processor's first editor
        until the processor goes, so closing an editor never waits for a running check; only
        unloading the plug-in does. Set by update::EditorHook; nullptr until an editor with update
        checks has opened. Message thread. */
    std::unique_ptr<update::CheckerHold> updateChecker;

    /** Which layout the editor shows. Saved with the session; sessions from before it existed open
        in the full view. */
    enum class EditorView { full, compact };

    /** The editor's view and size as saved with the session. They are stored together, so a reader
        on any thread sees both from the same moment. */
    struct EditorLayout
    {
        EditorView view = EditorView::full;
        juce::Point<int> size;   ///< { 0, 0 } until an editor stored one or a state with one was restored

        bool operator== (const EditorLayout&) const = default;
    };

    /** The editor layout saved with the session. Callable from any thread. */
    EditorLayout getEditorLayout() const noexcept;

    /** Stores the view and the size in one write. A size with a zero or negative side keeps the
        stored size. Callable from any thread. */
    void setEditorLayout (EditorLayout) noexcept;

    /** Stores `wanted` only if the layout is still `expected`, in one step. False if another thread
        (a host restoring a session) wrote in between; nothing is stored then. */
    bool replaceEditorLayout (EditorLayout expected, EditorLayout wanted) noexcept;

    /** Parts of the layout. Each setter keeps the other part. Callable from any thread. */
    juce::Point<int> getEditorSize() const noexcept   { return getEditorLayout().size; }
    void setEditorSize (int width, int height) noexcept;
    EditorView getEditorView() const noexcept         { return getEditorLayout().view; }
    void setEditorView (EditorView) noexcept;

private:
    void processAudio (juce::AudioBuffer<float>& buffer, bool hostBypass) noexcept;
    void followTransport() noexcept;

    params::EngineSettings engineSettings { apvts };
    juce::AudioProcessorParameter* bypassParameter = nullptr;

    lufsmaxx::Limiter engine;
    int engineChannels = 0;         // 0 until prepareToPlay has run
    int engineMaxBlock = 0;
    juce::AudioBuffer<float> spareChannel;   // stands in if the host delivers fewer channels than prepared

    std::atomic<std::uint64_t> editorLayout { 0 };   // bit 32: compact; width in bits 16..31, height in bits 0..15

    std::atomic<bool> loudnessAutoReset { true };

    // Transport following for the auto reset (audio thread only).
    bool wasPlaying = false;
    double lastCallMs = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LufsMaxxProcessor)
};
