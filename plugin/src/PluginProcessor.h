#pragma once

#include <atomic>

#include <juce_audio_processors/juce_audio_processors.h>

#include "MeterBridge.h"
#include "Parameters.h"
#include "lufsmaxx/Limiter.h"

namespace activation { class LicenceManager; }

/** The LufsMaxx audio processor: parameters, state, and the audio callback around the engine.

    What the editor and the licence component use:
    - `apvts`: every parameter (IDs in Parameters.h), for attachments.
    - `meters`: levels, loudness and history for the displays (see MeterBridge.h).
    - `processingEnabled`: set to false to pass audio through unprocessed.
    - `licence`: the licence activation, or nullptr in builds without it.
    - getEditorSize() / setEditorSize(): the editor size that is saved with the session.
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

    int getNumPrograms() override                               { return 1; }
    int getCurrentProgram() override                            { return 0; }
    void setCurrentProgram (int) override                       {}
    const juce::String getProgramName (int) override            { return {}; }
    void changeProgramName (int, const juce::String&) override  {}

    //==============================================================================
    /** State format: XML, root <LufsMaxxState formatVersion="..."> with one <PARAM id value>
        child per parameter (the AudioProcessorValueTreeState layout) and the editor size as
        root attributes. See PluginProcessor.cpp for the version history. */
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    /** Version written into saved states. Raise it when the meaning of saved data changes and
        add the conversion to setStateInformation(). */
    static constexpr int stateFormatVersion = 1;

    //==============================================================================
    /** All parameters. Use it for attachments; parameter IDs are in Parameters.h. */
    juce::AudioProcessorValueTreeState apvts;

    /** Meter data for the editor. */
    MeterBridge meters;

    /** While false the engine runs bypassed: audio passes through unprocessed, still delayed by
        the plug-in's latency so nothing shifts in the session. Driven by the licence component.
        May be written from any thread. */
    std::atomic<bool> processingEnabled { true };

    /** Licence activation (activation/LicenceManager.h); it keeps processingEnabled in step.
        nullptr in builds without activation (CMake option LUFSMAXX_ACTIVATION=OFF). */
    std::unique_ptr<activation::LicenceManager> licence;

    /** The editor size saved with the session; { 0, 0 } until an editor has stored one or a
        state containing one was restored. Callable from any thread. */
    juce::Point<int> getEditorSize() const noexcept;
    void setEditorSize (int width, int height) noexcept;

private:
    void processAudio (juce::AudioBuffer<float>& buffer, bool hostBypass) noexcept;

    params::EngineSettings engineSettings { apvts };
    juce::AudioProcessorParameter* bypassParameter = nullptr;

    lufsmaxx::Limiter engine;
    int engineChannels = 0;         // 0 until prepareToPlay has run
    int engineMaxBlock = 0;
    juce::AudioBuffer<float> spareChannel;   // stands in if the host delivers fewer channels than prepared

    std::atomic<std::uint32_t> editorSize { 0 };   // width in the high 16 bits, height in the low 16

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LufsMaxxProcessor)
};
