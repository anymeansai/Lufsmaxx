#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "activation/ActivationUI.h"
#include "update/UpdateUI.h"

#include <cmath>

#include "lufsmaxx/Tuning.h"

//==============================================================================
// Saved state
//
//   <LufsMaxxState formatVersion="3" pluginVersion="0.1.0" editorWidth="..." editorHeight="..."
//                  editorView="full" loudnessAutoReset="1" presetName="Init" presetKind="factory"
//                  programIndex="0">
//     <PARAM id="gain" value="0.0"/>
//     ...
//   </LufsMaxxState>
//
// Version history
//   1  first release.
//   2  adds loudnessAutoReset, presetName, presetKind and programIndex (all optional). New
//      defaults for Lift Amount, Soft Clip Mix and Punch Amount (0); states always hold every
//      parameter, so older sessions keep their values.
//   3  adds editorView ("full" or "compact"; optional, missing means full). editorWidth and
//      editorHeight are the size of that view.
//
// Rules for reading: a parameter that is missing takes its default, an unknown one is ignored, a
// value outside its range is brought into range. A missing loudnessAutoReset means on, missing
// preset attributes mean no current preset, a missing or unknown editorView means full. A state
// without formatVersion, or with a higher one than this build knows, is read by the same rules.
namespace
{
    namespace state_key
    {
        constexpr const char* root           = "LufsMaxxState";
        constexpr const char* formatVersion  = "formatVersion";
        constexpr const char* pluginVersion  = "pluginVersion";
        constexpr const char* editorWidth    = "editorWidth";
        constexpr const char* editorHeight   = "editorHeight";
        constexpr const char* editorView     = "editorView";
        constexpr const char* autoReset      = "loudnessAutoReset";

        // Names the AudioProcessorValueTreeState uses for its children. They are part of every
        // saved session, so they are fixed.
        constexpr const char* parameter      = "PARAM";
        constexpr const char* parameterId    = "id";
        constexpr const char* parameterValue = "value";
    }

    constexpr int maxEditorDimension = 0xffff;

    /** The editor layout as one number: bit 32 is set for the compact view, the width is in bits
        16..31 and the height in bits 0..15 (each side kept within 0..maxEditorDimension). */
    std::uint64_t pack (LufsMaxxProcessor::EditorLayout layout) noexcept
    {
        const std::uint64_t compact = layout.view == LufsMaxxProcessor::EditorView::compact ? 1 : 0;
        const auto width = (std::uint64_t) juce::jlimit (0, maxEditorDimension, layout.size.x);
        const auto height = (std::uint64_t) juce::jlimit (0, maxEditorDimension, layout.size.y);
        return (compact << 32) | (width << 16) | height;
    }

    LufsMaxxProcessor::EditorLayout unpack (std::uint64_t packed) noexcept
    {
        return { ((packed >> 32) & 1u) != 0 ? LufsMaxxProcessor::EditorView::compact : LufsMaxxProcessor::EditorView::full,
                 { (int) ((packed >> 16) & 0xffffu), (int) (packed & 0xffffu) } };
    }

    // The engine is prepared for a block size inside these limits, whatever the host announces;
    // processAudio() splits what actually arrives into pieces of that size. The lower limit keeps
    // a host that announces a tiny block and then delivers more from driving the engine a few
    // samples at a time; the upper limit keeps a huge announcement from reserving memory for it.
    constexpr int minEngineBlock = 256;
    constexpr int maxEngineBlock = 4096;

    constexpr double fallbackSampleRate = 44100.0;   // for a host that announces none

    // A host that stops calling the plug-in while its transport is stopped never shows us a
    // stopped block. A pause in the calls at least this long, followed by playback, counts as a
    // new start for the loudness auto reset (real-time processing only).
    constexpr double transportGapMs = 1000.0;

    /** Reads a saved number. Values come back from XML as text; anything that is not a plain
        finite number is rejected. */
    bool readNumber (const juce::var& saved, float& result)
    {
        float value = 0.0f;

        if (saved.isString())
        {
            const auto text = saved.toString().trim();

            if (text.isEmpty() || ! text.containsOnly ("0123456789.eE+-"))
                return false;

            value = text.getFloatValue();
        }
        else if (saved.isInt() || saved.isInt64() || saved.isDouble() || saved.isBool())
        {
            value = (float) (double) saved;
        }
        else
        {
            return false;
        }

        if (! std::isfinite (value))
            return false;

        result = value;
        return true;
    }
}

//==============================================================================
LufsMaxxProcessor::LufsMaxxProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, state_key::root, params::createLayout())
{
    bypassParameter = apvts.getParameter (params::id::bypass);
    jassert (bypassParameter != nullptr);

   #if LUFSMAXX_ACTIVATION
    licence = activation::createPluginLicence (processingEnabled);   // not activated: processing stays off
   #endif
}

LufsMaxxProcessor::~LufsMaxxProcessor() = default;

//==============================================================================
bool LufsMaxxProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();

    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainInputChannelSet() == out;
}

void LufsMaxxProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const double rate = sampleRate > 0.0 ? sampleRate : fallbackSampleRate;

    engineChannels = juce::jlimit (1, lufsmaxx::kMaxChannels, getTotalNumOutputChannels());
    engineMaxBlock = juce::jlimit (minEngineBlock, maxEngineBlock, samplesPerBlock);

    engine.prepare (rate, engineChannels, engineMaxBlock);

    // The engine's delay is fixed for a sample rate and does not depend on the settings, so the
    // host is told once here and bypass, Delta and a disabled engine all stay in time.
    setLatencySamples (engine.latencySamples());

    spareChannel.setSize (1, engineMaxBlock, false, false, true);
    spareChannel.clear();

    meters.prepare (rate, engineChannels);
}

void LufsMaxxProcessor::releaseResources()
{
    // The engine keeps its buffers: hosts stop and restart processing often, and prepareToPlay
    // sizes everything again anyway.
}

void LufsMaxxProcessor::reset()
{
    if (engineChannels > 0)
    {
        engine.reset();
        meters.resetLevels();
    }
}

juce::AudioProcessorParameter* LufsMaxxProcessor::getBypassParameter() const
{
    return bypassParameter;
}

//==============================================================================
void LufsMaxxProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processAudio (buffer, false);
}

void LufsMaxxProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Only reached in hosts or wrappers that bypass without using the bypass parameter. The
    // engine's bypass keeps the latency, which the default implementation would not.
    processAudio (buffer, true);
}

void LufsMaxxProcessor::processAudio (juce::AudioBuffer<float>& buffer, bool hostBypass) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    // Output channels that have no input would carry whatever was in the buffer.
    for (int channel = getTotalNumInputChannels(); channel < numChannels; ++channel)
        buffer.clear (channel, 0, numSamples);

    if (numSamples <= 0 || numChannels <= 0 || engineChannels <= 0)
        return;

    followTransport();

    lufsmaxx::Settings settings;
    engineSettings.fill (settings);

    const float gainLinear = std::pow (10.0f, settings.gainDb * 0.05f);

    if (hostBypass || ! processingEnabled.load (std::memory_order_relaxed))
        settings.bypass = true;

    // The engine takes at most the block size it was prepared with. Hosts sometimes deliver more
    // than they announced, so larger blocks are processed in pieces (the engine gives the same
    // output however the audio is split).
    float* io[lufsmaxx::kMaxChannels] = {};

    for (int offset = 0; offset < numSamples;)
    {
        const int count = juce::jmin (engineMaxBlock, numSamples - offset);

        for (int channel = 0; channel < engineChannels; ++channel)
        {
            if (channel < numChannels)
            {
                io[channel] = buffer.getWritePointer (channel, offset);
            }
            else
            {
                // Fewer channels than prepared for (a host that changed the layout without
                // telling us): feed the engine a copy of the first channel and drop the result.
                spareChannel.copyFrom (0, 0, buffer, 0, offset, count);
                io[channel] = spareChannel.getWritePointer (0);
            }
        }

        meters.pushInput (io, count, gainLinear);
        engine.process (io, count, settings);
        meters.push (engine.meters(), io, count);

        offset += count;
    }

    // More channels than prepared for: never let unprocessed audio through on the extra ones.
    for (int channel = engineChannels; channel < numChannels; ++channel)
        buffer.copyFrom (channel, 0, buffer, 0, 0, numSamples);
}

void LufsMaxxProcessor::followTransport() noexcept
{
    bool playing = false;

    if (auto* head = getPlayHead())
        if (const auto position = head->getPosition())
            playing = position->getIsPlaying();

    const double now = juce::Time::getMillisecondCounterHiRes();
    const bool resumedAfterGap = playing && wasPlaying && ! isNonRealtime()
                                 && lastCallMs > 0.0 && now - lastCallMs >= transportGapMs;

    if (playing && (! wasPlaying || resumedAfterGap) && loudnessAutoReset.load (std::memory_order_relaxed))
        meters.resetLoudness();

    wasPlaying = playing;
    lastCallMs = now;
}

bool LufsMaxxProcessor::getLoudnessAutoReset() const noexcept
{
    return loudnessAutoReset.load (std::memory_order_relaxed);
}

void LufsMaxxProcessor::setLoudnessAutoReset (bool shouldReset) noexcept
{
    if (loudnessAutoReset.exchange (shouldReset, std::memory_order_relaxed) != shouldReset)
        updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

std::array<float, lufsmaxx::kNumBands - 1> LufsMaxxProcessor::crossoverFrequenciesHz() noexcept
{
    const auto& crossover = lufsmaxx::fittedTuning().multiband.crossover;
    std::array<float, lufsmaxx::kNumBands - 1> result {};

    for (size_t i = 0; i < result.size(); ++i)
        result[i] = crossover.freqHz[i];

    return result;
}

//==============================================================================
int LufsMaxxProcessor::getNumPrograms()
{
    return juce::jmax (1, presetManager.numFactoryPresets());
}

int LufsMaxxProcessor::getCurrentProgram()
{
    return juce::jlimit (0, getNumPrograms() - 1, presetManager.programIndex());
}

void LufsMaxxProcessor::setCurrentProgram (int index)
{
    presetManager.loadFactory (index);
}

const juce::String LufsMaxxProcessor::getProgramName (int index)
{
    return presetManager.factoryPreset (index).name;
}

//==============================================================================
juce::AudioProcessorEditor* LufsMaxxProcessor::createEditor()
{
    return new LufsMaxxEditor (*this);
}

LufsMaxxProcessor::EditorLayout LufsMaxxProcessor::getEditorLayout() const noexcept
{
    return unpack (editorLayout.load (std::memory_order_relaxed));
}

void LufsMaxxProcessor::setEditorLayout (EditorLayout layout) noexcept
{
    if (layout.size.x > 0 && layout.size.y > 0)
        editorLayout.store (pack (layout), std::memory_order_relaxed);
    else
        setEditorView (layout.view);   // keeps the stored size
}

bool LufsMaxxProcessor::replaceEditorLayout (EditorLayout expected, EditorLayout wanted) noexcept
{
    auto old = pack (expected);
    return editorLayout.compare_exchange_strong (old, pack (wanted), std::memory_order_relaxed);
}

void LufsMaxxProcessor::setEditorSize (int width, int height) noexcept
{
    if (width <= 0 || height <= 0)
        return;

    auto old = editorLayout.load (std::memory_order_relaxed);

    while (! editorLayout.compare_exchange_weak (old, pack ({ unpack (old).view, { width, height } }), std::memory_order_relaxed))
    {
    }
}

void LufsMaxxProcessor::setEditorView (EditorView view) noexcept
{
    auto old = editorLayout.load (std::memory_order_relaxed);

    while (! editorLayout.compare_exchange_weak (old, pack ({ view, unpack (old).size }), std::memory_order_relaxed))
    {
    }
}

//==============================================================================
void LufsMaxxProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();   // a detached copy with the current parameter values

    // Always write the parameters in their declared order, so that the same settings give the
    // same bytes whether or not a state was restored before (hosts compare saved states).
    int position = 0;

    for (auto* parameter : getParameters())
    {
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
        {
            const auto entry = state.getChildWithProperty (state_key::parameterId, ranged->getParameterID());

            if (entry.isValid())
                state.moveChild (state.indexOf (entry), position++, nullptr);
        }
    }

    state.setProperty (state_key::formatVersion, stateFormatVersion, nullptr);
    state.setProperty (state_key::pluginVersion, JucePlugin_VersionString, nullptr);

    const auto layout = getEditorLayout();   // the view and the size from the same moment

    if (layout.size.x > 0 && layout.size.y > 0)
    {
        state.setProperty (state_key::editorWidth, layout.size.x, nullptr);
        state.setProperty (state_key::editorHeight, layout.size.y, nullptr);
    }

    state.setProperty (state_key::editorView, layout.view == EditorView::compact ? "compact" : "full", nullptr);

    state.setProperty (state_key::autoReset, getLoudnessAutoReset() ? 1 : 0, nullptr);
    presetManager.writeState (state);

    if (const auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void LufsMaxxProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary (data, sizeInBytes);

    // Not our data: keep the current settings instead of resetting them.
    if (xml == nullptr || ! xml->hasTagName (state_key::root))
        return;

    const auto saved = juce::ValueTree::fromXml (*xml);

    if (! saved.isValid())
        return;

    // Conversions from older formats go here, keyed on this number (0 = attribute missing).
    // Versions 2 and 3 only added optional attributes (read below), so nothing needs converting yet.
    [[maybe_unused]] const int savedVersion = saved.getProperty (state_key::formatVersion, 0);

    // Build a complete, clean state: every parameter of this build exactly once, with the saved
    // value if there is a usable one and the default otherwise. Unknown entries are left out.
    juce::ValueTree clean (state_key::root);

    for (auto* parameter : getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter);

        if (ranged == nullptr)
            continue;

        const auto& range = ranged->getNormalisableRange();
        float value = ranged->convertFrom0to1 (ranged->getDefaultValue());

        const auto entry = saved.getChildWithProperty (state_key::parameterId, ranged->getParameterID());

        if (float savedValue = 0.0f; entry.isValid() && readNumber (entry[state_key::parameterValue], savedValue))
            value = range.snapToLegalValue (savedValue);

        juce::ValueTree child (state_key::parameter);
        child.setProperty (state_key::parameterId, ranged->getParameterID(), nullptr);
        child.setProperty (state_key::parameterValue, value, nullptr);
        clean.appendChild (child, nullptr);
    }

    apvts.replaceState (clean);

    // replaceState() only sets a parameter whose value it believes changed, judged against a
    // snapped copy: a switch that a host or a preset left at a raw 0.3 counts as "off" there and
    // would keep reading 0.3. Put every parameter exactly on its restored value.
    for (const auto& child : clean)
    {
        if (auto* parameter = apvts.getParameter (child[state_key::parameterId].toString()))
        {
            const auto normalised = parameter->convertTo0to1 ((float) child[state_key::parameterValue]);

            if (std::abs (parameter->getValue() - normalised) > 1.0e-6f)
                parameter->setValueNotifyingHost (normalised);
        }
    }

    // Optional (format 3): a missing or unknown view, as in older sessions, means the full view.
    const auto view = saved[state_key::editorView].toString() == "compact" ? EditorView::compact
                                                                           : EditorView::full;

    // The editor size is optional; a state without one leaves the current size alone. The view and
    // the size are stored together, so an open editor never sees one without the other.
    const int width = saved.getProperty (state_key::editorWidth, 0);
    const int height = saved.getProperty (state_key::editorHeight, 0);

    if (width > 0 && height > 0 && width <= maxEditorDimension && height <= maxEditorDimension)
        setEditorLayout ({ view, { width, height } });
    else
        setEditorView (view);

    // Optional (format 2): older sessions get the default, on.
    bool autoReset = true;

    if (float savedFlag = 0.0f; saved.hasProperty (state_key::autoReset) && readNumber (saved[state_key::autoReset], savedFlag))
        autoReset = savedFlag >= 0.5f;

    loudnessAutoReset.store (autoReset, std::memory_order_relaxed);

    // After the parameters, so the preset manager can tell whether they still match the preset.
    presetManager.readState (saved);
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new LufsMaxxProcessor();
}
