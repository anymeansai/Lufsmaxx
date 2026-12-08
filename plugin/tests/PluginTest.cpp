// Tests for the plug-in's plumbing around the engine: parameter defaults, descriptions, factory
// and user presets, the saved state (auto reset, preset name, older states) and the meter bridge
// (spectrum taps, reduction peaks, automatic loudness reset). Runs against the real processor.

#include <cmath>
#include <iostream>
#include <map>
#include <set>

#include <juce_audio_processors/juce_audio_processors.h>

#include "Descriptions.h"
#include "LufsMaxxPresets.h"
#include "MeterBridge.h"
#include "Parameters.h"
#include "PluginProcessor.h"
#include "presets/PresetManager.h"

namespace
{
int checks = 0, failures = 0;

void expect (bool ok, const juce::String& what)
{
    ++checks;

    if (! ok)
    {
        ++failures;
        std::cout << "  FAIL: " << what << "\n";
    }
}

void section (const char* name)
{
    std::cout << name << "\n";
}

juce::RangedAudioParameter& param (LufsMaxxProcessor& p, const char* id)
{
    auto* parameter = p.apvts.getParameter (id);
    jassert (parameter != nullptr);
    return *parameter;
}

float valueOf (LufsMaxxProcessor& p, const char* id)
{
    auto& parameter = param (p, id);
    return parameter.convertFrom0to1 (parameter.getValue());
}

void set (LufsMaxxProcessor& p, const char* id, float value)
{
    auto& parameter = param (p, id);
    parameter.setValueNotifyingHost (parameter.convertTo0to1 (value));
}

bool near (float a, float b, float tolerance = 1.0e-4f)
{
    return std::abs (a - b) <= tolerance;
}

std::map<juce::String, float> storedValues (LufsMaxxProcessor& p)
{
    std::map<juce::String, float> values;

    for (auto* parameter : p.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
            if (presets::PresetManager::isStoredInPresets (ranged->getParameterID()))
                values[ranged->getParameterID()] = ranged->convertFrom0to1 (ranged->getValue());

    return values;
}

bool sameValues (const std::map<juce::String, float>& a, const std::map<juce::String, float>& b)
{
    if (a.size() != b.size())
        return false;

    for (const auto& [id, value] : a)
    {
        const auto other = b.find (id);

        if (other == b.end() || ! near (value, other->second, 1.0e-3f))
            return false;
    }

    return true;
}

juce::MemoryBlock stateOf (LufsMaxxProcessor& p)
{
    juce::MemoryBlock block;
    p.getStateInformation (block);
    return block;
}

std::unique_ptr<juce::XmlElement> stateXml (const juce::MemoryBlock& block)
{
    return juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
}

struct TempFolder
{
    juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getNonexistentChildFile ("lufsmaxx-preset-test", "", false);

    TempFolder()  { dir.createDirectory(); }
    ~TempFolder() { dir.deleteRecursively(); }
};

/** A play head whose transport the test switches. */
struct FakePlayHead final : public juce::AudioPlayHead
{
    bool playing = false;
    bool known = true;

    juce::Optional<PositionInfo> getPosition() const override
    {
        if (! known)
            return {};

        PositionInfo info;
        info.setIsPlaying (playing);
        return info;
    }
};

void processBlocks (LufsMaxxProcessor& p, int count, float level = 0.25f)
{
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    juce::Random random (1);

    for (int b = 0; b < count; ++b)
    {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                buffer.setSample (c, i, level * (random.nextFloat() * 2.0f - 1.0f));

        p.processBlock (buffer, midi);
    }
}

//==============================================================================
void testDefaults()
{
    section ("defaults");
    LufsMaxxProcessor p;

    expect (near (valueOf (p, params::id::lift), 0.0f), "Lift Amount defaults to 0 dB");
    expect (near (valueOf (p, params::id::clipMix), 0.0f), "Soft Clip Mix defaults to 0 %");
    expect (near (valueOf (p, params::id::punch), 0.0f), "Punch Amount defaults to 0 %");
    expect (near (valueOf (p, params::id::character), 2.0f), "Character stays at 2.00");
    expect (near (valueOf (p, params::id::output), -0.1f), "Output defaults to -0.1 dB");
    expect (near (valueOf (p, params::id::gain), 0.0f), "Gain defaults to 0 dB");

    for (const auto* id : { params::id::liftOn, params::id::clipOn, params::id::punchOn, params::id::link,
                            params::id::truePeak, params::id::dc, params::id::delta, params::id::bypass })
        expect (valueOf (p, id) < 0.5f, juce::String (id) + " is off by default");

    expect (param (p, params::id::link).getName (64) == "Gain Match", "link is shown as Gain Match");
    expect (! param (p, params::id::link).isAutomatable(), "Gain Match is not automatable");
    expect (p.getLoudnessAutoReset(), "loudness auto reset is on by default");

    const auto preset = p.presetManager.currentPreset();
    expect (preset.isFactory && preset.name == "Init", "a new instance stands on Init");
    expect (! p.presetManager.isModified(), "a new instance is not modified");

    const auto edges = LufsMaxxProcessor::crossoverFrequenciesHz();
    expect (edges[0] > 80.0f && edges[0] < 200.0f && edges[1] > 800.0f && edges[1] < 2500.0f
            && edges[2] > 4000.0f && edges[2] < 10000.0f, "crossover frequencies are the fitted band edges");
}

//==============================================================================
void testDescriptions()
{
    section ("descriptions");
    LufsMaxxProcessor p;

    std::set<std::string> keys;

    for (const auto& entry : descriptions::all())
    {
        expect (keys.insert (entry.key).second, juce::String ("unique key ") + entry.key);
        expect (juce::String (entry.title).isNotEmpty(), juce::String ("title for ") + entry.key);

        const auto length = juce::String::fromUTF8 (entry.text).length();
        expect (length >= 30 && length <= 170, juce::String ("text length for ") + entry.key + ": " + juce::String (length));
    }

    for (auto* parameter : p.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
            expect (descriptions::find (ranged->getParameterID().toStdString()) != nullptr,
                    "description for parameter " + ranged->getParameterID());

    std::set<juce::String> optionTexts;

    for (const auto& [id, count] : { std::pair { params::id::style, 4 }, std::pair { params::id::clipShape, 3 } })
    {
        for (int i = 0; i < count; ++i)
        {
            const auto key = descriptions::choiceKey (id, i);
            expect (key.isNotEmpty() && descriptions::find (key.toStdString()) != nullptr, "description for " + key);
            expect (optionTexts.insert (descriptions::text (key.toStdString())).second, "own text for " + key);
        }

        expect (descriptions::choiceKey (id, count).isEmpty(), "no key past the last option");
    }

    expect (descriptions::choiceKey (params::id::style, 0) == "style.open", "choice key format");
    expect (descriptions::choiceKey (params::id::clipShape, 2) == "clipShape.high", "choice key format, clip");

    using namespace descriptions::key;

    for (const auto* key : { presetMenu, presetPrevious, presetNext, presetSave, presetSaveAs, presetRename,
                             presetDelete, presetReveal, presetModified, loudnessReset, loudnessAutoReset,
                             viewCompact, viewExpand, viewSpectrum, viewHistory, historyMarks, meterInput,
                             meterOutput, meterReduction, meterCatch, meterBands, meterBand0, meterBand1,
                             meterBand2, meterBand3, meterLift, meterSpeed, meterMomentary, meterShortTerm,
                             meterIntegrated, meterTruePeak })
        expect (descriptions::find (key) != nullptr, juce::String ("description for tool ") + key);

    expect (descriptions::tooltip (params::id::gain).startsWith ("Gain\n"), "tooltip is title, newline, text");
    expect (descriptions::tooltip ("no.such.key").isEmpty(), "unknown key gives an empty tooltip");
    expect (juce::String (descriptions::bandMeterKey (2)) == meterBand2, "band meter keys");
}

//==============================================================================
void testFactoryPresets()
{
    section ("factory presets");
    LufsMaxxProcessor p;
    auto& manager = p.presetManager;

    const juce::StringArray expectedNames { "Init", "Transparent Ceiling", "Loud and Clean", "Punchy Drums",
                                            "Dense Glue", "Clip Then Limit", "Streaming Safe",
                                            "Lift Quiet Parts", "Wide Mix", "Hard Hitting" };

    expect (manager.numFactoryPresets() == expectedNames.size(), "ten factory presets");
    expect (p.getNumPrograms() == expectedNames.size(), "the host sees them as programs");

    for (int i = 0; i < expectedNames.size(); ++i)
    {
        const auto preset = manager.factoryPreset (i);
        expect (preset.name == expectedNames[i], "factory preset " + juce::String (i) + " is " + expectedNames[i]);
        expect (p.getProgramName (i) == expectedNames[i], "program name " + juce::String (i));
        expect (preset.category.isNotEmpty() && preset.description.length() > 20 && preset.description.length() <= 170,
                "category and one-line description for " + preset.name);
        expect (preset.isFactory && preset.factoryIndex == i, "factory flags for " + preset.name);
    }

    // The embedded files themselves: every stored parameter present, known, in range, on its step.
    std::set<juce::String> storedIds;

    for (auto* parameter : p.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
            if (presets::PresetManager::isStoredInPresets (ranged->getParameterID()))
                storedIds.insert (ranged->getParameterID());

    expect (LufsMaxxPresets::namedResourceListSize == expectedNames.size(), "one embedded file per preset");

    for (int i = 0; i < LufsMaxxPresets::namedResourceListSize; ++i)
    {
        int size = 0;
        const auto* data = LufsMaxxPresets::getNamedResource (LufsMaxxPresets::namedResourceList[i], size);
        const auto xml = juce::parseXML (juce::String::fromUTF8 (data, size));
        const juce::String file (LufsMaxxPresets::originalFilenames[i]);

        expect (xml != nullptr && xml->hasTagName ("LufsMaxxPreset"), file + " parses");

        if (xml == nullptr)
            continue;

        std::set<juce::String> seen;

        for (const auto* child : xml->getChildWithTagNameIterator ("PARAM"))
        {
            const auto id = child->getStringAttribute ("id");
            const auto value = (float) child->getDoubleAttribute ("value");
            auto* parameter = p.apvts.getParameter (id);

            expect (parameter != nullptr && storedIds.count (id) == 1, file + ": known stored parameter " + id);

            if (parameter == nullptr)
                continue;

            const auto& range = parameter->getNormalisableRange();
            expect (value >= range.start && value <= range.end, file + ": " + id + " in range");
            expect (near (range.snapToLegalValue (value), value, 1.0e-3f), file + ": " + id + " on its step");
            seen.insert (id);
        }

        expect (seen == storedIds, file + ": every stored parameter is set");
    }

    // Loading each one: values in range, not modified, program index follows.
    for (int i = 0; i < manager.numFactoryPresets(); ++i)
    {
        expect (manager.loadFactory (i), "load factory " + juce::String (i));
        expect (! manager.isModified(), "freshly loaded factory preset is not modified");
        expect (p.getCurrentProgram() == i, "current program follows");

        for (auto* parameter : p.getParameters())
        {
            const auto v = parameter->getValue();
            expect (v >= 0.0f && v <= 1.0f, "normalised value in range after loading " + manager.currentName());
        }

        const float output = valueOf (p, params::id::output);
        const bool streaming = manager.currentName() == "Streaming Safe";
        expect (near (output, streaming ? -1.0f : -0.1f, 1.0e-3f), "Output of " + manager.currentName());

        if (streaming)
            expect (valueOf (p, params::id::truePeak) > 0.5f, "Streaming Safe has True Peak on");
    }

    // Init equals the defaults.
    LufsMaxxProcessor fresh;
    expect (manager.loadFactory (0) && sameValues (storedValues (p), storedValues (fresh)), "Init holds the defaults");

    // Modified flag; monitoring switches do not count and are not touched by presets.
    manager.loadFactory (3);
    set (p, params::id::bypass, 1.0f);
    set (p, params::id::link, 1.0f);
    expect (! manager.isModified(), "bypass and Gain Match do not mark a preset modified");
    set (p, params::id::gain, valueOf (p, params::id::gain) + 1.0f);
    expect (manager.isModified(), "changing Gain marks it modified");
    expect (manager.reloadCurrent() && ! manager.isModified(), "reloading discards the change");
    manager.loadFactory (6);
    expect (valueOf (p, params::id::bypass) > 0.5f && valueOf (p, params::id::link) > 0.5f,
            "loading a preset leaves Bypass and Gain Match alone");

    p.setCurrentProgram (4);
    expect (manager.currentName() == "Dense Glue" && p.getCurrentProgram() == 4, "setCurrentProgram loads the factory preset");
    expect (! manager.loadFactory (99) && manager.currentName() == "Dense Glue", "a bad index changes nothing");
}

//==============================================================================
void testUserPresets()
{
    section ("user presets");
    TempFolder temp;
    LufsMaxxProcessor p;
    auto& manager = p.presetManager;
    manager.setUserFolder (temp.dir);
    manager.setDeleteToTrash (false);

    expect (manager.userPresets().empty(), "empty folder, no user presets");
    expect (! manager.canSave() && manager.save().failed(), "Init cannot be overwritten");

    set (p, params::id::gain, 7.25f);
    set (p, params::id::output, -0.5f);
    set (p, params::id::style, 2.0f);
    set (p, params::id::clipOn, 1.0f);
    set (p, params::id::clipMix, 42.0f);
    set (p, params::id::clipShape, 2.0f);
    set (p, params::id::lift, 3.3f);
    set (p, params::id::stereoSustain, 17.0f);
    set (p, params::id::bypass, 1.0f);
    const auto saved = storedValues (p);

    const auto result = manager.saveAs ("My Master: v1", "test preset");
    expect (result.wasOk(), "save as works: " + result.getErrorMessage());
    expect (manager.currentPreset().isUser() && manager.currentName() == "My Master: v1", "the new preset is current");
    expect (! manager.isModified(), "not modified right after saving");
    expect (manager.canSave(), "a user preset can be overwritten");

    const auto file = manager.currentPreset().file;
    expect (file.existsAsFile() && file.getParentDirectory() == temp.dir && file.hasFileExtension ("lmxpreset"),
            "saved as a .lmxpreset file in the user folder");
    expect (! file.loadFileAsString().contains ("\"bypass\""), "bypass is not stored in presets");

    expect (manager.userPresets().size() == 1 && manager.userPresets().front().name == "My Master: v1", "listed");
    expect (manager.saveAs ("My Master: v1").failed(), "save as refuses an existing name");
    expect (manager.userPresetExists ("My Master: v1"), "userPresetExists");

    // Round trip: change everything, load it back.
    manager.loadFactory (9);
    expect (! sameValues (storedValues (p), saved), "values changed");
    expect (manager.loadUser (file), "load user preset");
    expect (sameValues (storedValues (p), saved), "round trip: every value equal");
    expect (! manager.isModified() && manager.currentName() == "My Master: v1", "loaded and current");

    // Save overwrites.
    set (p, params::id::character, 7.5f);
    expect (manager.isModified(), "modified after a change");
    expect (manager.save().wasOk() && ! manager.isModified(), "save keeps the change");
    manager.loadFactory (0);
    manager.loadUser (file);
    expect (near (valueOf (p, params::id::character), 7.5f, 1.0e-3f), "saved change is in the file");

    // Next / previous: factory presets, then user presets, wrapping.
    expect (manager.loadNext() && manager.currentName() == "Init", "next after the last user preset wraps to Init");
    expect (manager.loadPrevious() && manager.currentName() == "My Master: v1", "previous from Init wraps to the last");
    expect (manager.loadPrevious() && manager.currentName() == "Hard Hitting", "previous goes back into the factory list");

    // Rename keeps the saved settings, not the current ones.
    manager.loadUser (file);
    set (p, params::id::gain, 1.0f);
    expect (manager.renameCurrent ("Renamed").wasOk(), "rename works");
    const auto renamed = manager.currentPreset().file;
    expect (renamed.existsAsFile() && ! file.existsAsFile() && manager.currentName() == "Renamed", "file renamed");
    manager.loadUser (renamed);
    expect (near (valueOf (p, params::id::gain), 7.25f, 1.0e-3f), "renamed preset keeps its saved Gain");

    expect (manager.saveAs ("Second").wasOk() && manager.userPresets().size() == 2, "a second preset");
    manager.loadUser (renamed);
    expect (manager.renameCurrent ("Second").failed(), "rename refuses an existing name");

    // Delete.
    expect (manager.deleteCurrent().wasOk(), "delete works");
    expect (! renamed.existsAsFile() && ! manager.currentPreset().isValid() && ! manager.isModified(), "deleted, no preset current");
    expect (manager.userPresets().size() == 1, "one left");

    // A broken file is skipped, not fatal.
    temp.dir.getChildFile ("Broken.lmxpreset").replaceWithText ("<not xml");
    manager.refreshUserPresets();
    expect (manager.userPresets().size() == 1, "broken files are ignored");
    expect (! manager.loadUser (temp.dir.getChildFile ("Broken.lmxpreset")), "a broken file does not load");

    // An older or hand-made preset with a missing and an unknown parameter, a value out of range.
    temp.dir.getChildFile ("Partial.lmxpreset").replaceWithText (
        "<LufsMaxxPreset name=\"Partial\"><PARAM id=\"gain\" value=\"99\"/><PARAM id=\"future\" value=\"1\"/></LufsMaxxPreset>");
    expect (manager.loadUser (temp.dir.getChildFile ("Partial.lmxpreset")), "a partial preset loads");
    expect (near (valueOf (p, params::id::gain), 20.0f) && near (valueOf (p, params::id::character), 2.0f),
            "out of range is limited, missing takes the default");

    expect (presets::PresetManager::defaultUserFolder().getFullPathName().endsWith (
                juce::File::getSeparatorString() + juce::String ("Anymeans") + juce::File::getSeparatorString()
                + "LufsMaxx" + juce::File::getSeparatorString() + "Presets"),
            "default folder is <app data>/Anymeans/LufsMaxx/Presets");
}

//==============================================================================
void testState()
{
    section ("state");
    TempFolder temp;

    {
        LufsMaxxProcessor a;
        a.presetManager.loadFactory (2);
        set (a, params::id::gain, 11.0f);
        a.setLoudnessAutoReset (false);
        a.setEditorSize (900, 500);

        const auto block = stateOf (a);
        expect (block == stateOf (a), "same settings, same bytes");

        const auto xml = stateXml (block);
        expect (xml != nullptr && xml->getIntAttribute ("formatVersion") == LufsMaxxProcessor::stateFormatVersion
                && xml->getStringAttribute ("presetName") == "Loud and Clean"
                && xml->getStringAttribute ("presetKind") == "factory"
                && xml->getIntAttribute ("loudnessAutoReset", 1) == 0
                && xml->getIntAttribute ("programIndex") == 2, "state holds auto reset, preset and program");

        LufsMaxxProcessor b;
        b.setStateInformation (block.getData(), (int) block.getSize());
        expect (! b.getLoudnessAutoReset(), "auto reset off restored");
        expect (b.presetManager.currentName() == "Loud and Clean" && b.presetManager.currentPreset().isFactory,
                "preset name restored");
        expect (b.presetManager.isModified(), "modified flag restored (Gain differs from the preset)");
        expect (b.getCurrentProgram() == 2, "program restored");
        expect (sameValues (storedValues (a), storedValues (b)), "parameters restored");
        expect (b.getEditorSize() == juce::Point<int> (900, 500), "editor size restored");

        // A switch left at a raw in-between value (hosts may send any 0..1) lands exactly on the
        // restored value, even though it already read as "off".
        LufsMaxxProcessor c;
        param (c, params::id::liftOn).setValueNotifyingHost (0.3f);
        c.setStateInformation (block.getData(), (int) block.getSize());
        expect (param (c, params::id::liftOn).getValue() < 1.0e-6f, "restore puts switches exactly on their value");
    }

    {
        // A user preset in the state.
        LufsMaxxProcessor a;
        a.presetManager.setUserFolder (temp.dir);
        set (a, params::id::punchOn, 1.0f);
        set (a, params::id::punch, 55.0f);
        expect (a.presetManager.saveAs ("Session Preset").wasOk(), "user preset for the state test");
        const auto block = stateOf (a);

        LufsMaxxProcessor b;
        b.presetManager.setUserFolder (temp.dir);
        b.setStateInformation (block.getData(), (int) block.getSize());
        expect (b.presetManager.currentPreset().isUser() && b.presetManager.currentName() == "Session Preset"
                && ! b.presetManager.isModified(), "user preset restored by name");
        expect (b.getLoudnessAutoReset(), "auto reset on restored");

        // On a computer without the file: the name stays, not modified.
        LufsMaxxProcessor c;
        c.presetManager.setUserFolder (temp.dir.getChildFile ("elsewhere"));
        c.setStateInformation (block.getData(), (int) block.getSize());
        expect (c.presetManager.currentName() == "Session Preset" && ! c.presetManager.isModified(),
                "missing user preset file keeps the name");
    }

    {
        // A state written by version 1 (no auto reset, no preset attributes; Character missing,
        // Lift out of range, an unknown parameter).
        const juce::String old =
            "<LufsMaxxState formatVersion=\"1\" pluginVersion=\"0.4.1\" editorWidth=\"1000\" editorHeight=\"600\">"
            "<PARAM id=\"gain\" value=\"6.5\"/><PARAM id=\"output\" value=\"-0.3\"/>"
            "<PARAM id=\"lift\" value=\"30\"/><PARAM id=\"punch\" value=\"40\"/><PARAM id=\"clipMix\" value=\"50\"/>"
            "<PARAM id=\"retired\" value=\"1\"/></LufsMaxxState>";

        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (old), block);

        LufsMaxxProcessor p;
        p.setLoudnessAutoReset (false);
        p.setStateInformation (block.getData(), (int) block.getSize());

        expect (near (valueOf (p, params::id::gain), 6.5f) && near (valueOf (p, params::id::output), -0.3f),
                "older state: saved values");
        expect (near (valueOf (p, params::id::lift), 10.0f), "older state: out of range limited");
        expect (near (valueOf (p, params::id::punch), 40.0f) && near (valueOf (p, params::id::clipMix), 50.0f),
                "older state: older values kept, not the new defaults");
        expect (near (valueOf (p, params::id::character), 2.0f), "older state: missing takes the default");
        expect (p.getLoudnessAutoReset(), "older state: auto reset on");
        expect (! p.presetManager.currentPreset().isValid() && ! p.presetManager.isModified(),
                "older state: no current preset");
        expect (p.getCurrentProgram() == 0, "older state: program 0");

        // Not our data: nothing changes.
        set (p, params::id::gain, 3.0f);
        const char junk[] = "nonsense";
        p.setStateInformation (junk, (int) sizeof (junk));
        expect (near (valueOf (p, params::id::gain), 3.0f), "foreign data is ignored");
    }
}

//==============================================================================
void testMeterBridge()
{
    section ("meter bridge");

    {
        MeterBridge bridge;
        bridge.prepare (48000.0, 2);
        expect (near (bridge.sampleRate(), 48000.0f), "tap sample rate");

        std::vector<float> left (1000), right (1000);

        for (int i = 0; i < 1000; ++i)
        {
            left[(size_t) i] = (float) i * 0.001f;
            right[(size_t) i] = 0.5f;
        }

        const float* input[] = { left.data(), right.data() };
        bridge.pushInput (input, 1000, 2.0f);

        std::vector<float> got (8192);
        expect (bridge.readLatest (MeterBridge::Tap::input, got.data(), 256) == 256, "input tap: 256 latest");
        expect (near (got[255], (0.999f + 0.5f) * 0.5f * 2.0f) && near (got[0], (0.744f + 0.5f) * 0.5f * 2.0f),
                "input tap: mono sum times gain, oldest first");
        expect (bridge.readLatest (MeterBridge::Tap::output, got.data(), 256) == 0, "output tap still empty");
        expect (bridge.readLatest (MeterBridge::Tap::input, got.data(), 5000) == 1000, "no more than was written");

        lufsmaxx::MeterFrame frame;
        bridge.push (frame, input, 1000);
        expect (bridge.readLatest (MeterBridge::Tap::output, got.data(), 1) == 1 && near (got[0], (0.999f + 0.5f) * 0.5f),
                "output tap: mono sum");

        // Wrapping the ring.
        std::vector<float> big (40000, 0.25f);
        const float* bigInput[] = { big.data(), big.data() };
        bridge.pushInput (bigInput, 40000, 1.0f);
        expect (bridge.readLatest (MeterBridge::Tap::input, got.data(), 256) == 256 && near (got[0], 0.25f),
                "tap after wrapping");
        expect (bridge.tapSamplesWritten (MeterBridge::Tap::input) == 41000u, "samples counted");

        const auto resets = bridge.loudnessResetCount();
        bridge.resetLoudness();
        expect (bridge.loudnessResetCount() == resets + 1, "audio-side reset counted");
    }

    {
        // Reduction peaks.
        std::vector<MeterBridge::HistoryPoint> points (100);
        const auto bump = [&points] (int centre, float height)
        {
            for (int i = -3; i <= 3; ++i)
                points[(size_t) (centre + i)].reductionDb = juce::jmax (points[(size_t) (centre + i)].reductionDb,
                                                                       height * (1.0f - (float) std::abs (i) / 4.0f));
        };

        bump (10, 2.0f);
        bump (30, 6.0f);
        bump (50, 0.8f);
        bump (70, 3.0f);
        points[85].reductionDb = 0.05f;   // below the minimum: not a peak
        points[97].reductionDb = 1.0f;    // still rising at the end: not counted yet
        points[98].reductionDb = 3.0f;
        points[99].reductionDb = 6.0f;

        const auto found = MeterBridge::findReductionPeaks (points.data(), (int) points.size());
        expect (found.numPeaks == 4, "four complete peaks, got " + juce::String (found.numPeaks));
        expect (found.deepest.index == 30 && near (found.deepest.reductionDb, 6.0f), "deepest peak");
        expect (found.lightest.index == 50 && near (found.lightest.reductionDb, 0.8f), "lightest peak");

        MeterBridge::ReductionPeak list[8];
        const int n = MeterBridge::listReductionPeaks (points.data(), (int) points.size(), list, 8);
        expect (n == 4 && list[0].index == 10 && list[3].index == 70, "peak list, oldest first");

        // Ripple of sustained limiting is not a peak; a run starting on a falling slope is not one either.
        std::vector<MeterBridge::HistoryPoint> ripple (50);

        for (size_t i = 0; i < ripple.size(); ++i)
            ripple[i].reductionDb = 5.0f - (float) i * 0.01f + ((i % 2) != 0 ? 0.2f : 0.0f);

        expect (MeterBridge::findReductionPeaks (ripple.data(), (int) ripple.size()).numPeaks == 0, "ripple is not a peak");
        expect (MeterBridge::findReductionPeaks (nullptr, 10).numPeaks == 0, "null input");
    }
}

//==============================================================================
void testAutoReset()
{
    section ("loudness auto reset");
    LufsMaxxProcessor p;
    FakePlayHead playHead;
    p.setPlayHead (&playHead);
    p.setRateAndBufferSizeDetails (48000.0, 512);
    p.prepareToPlay (48000.0, 512);

    auto resets = p.meters.loudnessResetCount();

    playHead.playing = false;
    processBlocks (p, 50);
    expect (p.meters.loudnessResetCount() == resets, "no reset while stopped");

    playHead.playing = true;
    processBlocks (p, 1);
    expect (p.meters.loudnessResetCount() == resets + 1, "reset when playback starts");

    processBlocks (p, 120);
    expect (p.meters.loudnessResetCount() == resets + 1, "no reset while playing");
    expect (p.meters.readLoudness().integratedLufs > -70.0f, "integrated loudness measured while playing");

    playHead.playing = false;
    processBlocks (p, 5);
    playHead.playing = true;
    processBlocks (p, 1);
    expect (p.meters.loudnessResetCount() == resets + 2, "reset again on the next start");

    p.setLoudnessAutoReset (false);
    playHead.playing = false;
    processBlocks (p, 5);
    playHead.playing = true;
    processBlocks (p, 60);
    expect (p.meters.loudnessResetCount() == resets + 2, "no reset with auto reset off");
    expect (p.meters.readLoudness().integratedLufs > -70.0f, "measurement kept with auto reset off");

    // Switching it on during playback does not reset by itself.
    p.setLoudnessAutoReset (true);
    processBlocks (p, 5);
    expect (p.meters.loudnessResetCount() == resets + 2, "turning it on mid-play does not reset");

    // A host without transport information never resets.
    playHead.known = false;
    processBlocks (p, 5);
    playHead.known = true;
    playHead.playing = false;
    processBlocks (p, 2);
    expect (p.meters.loudnessResetCount() == resets + 2, "stopping does not reset");

    // Both taps carry audio once the processor runs.
    std::vector<float> samples (1024);
    expect (p.meters.readLatest (MeterBridge::Tap::input, samples.data(), 1024) == 1024, "processor feeds the input tap");
    expect (p.meters.readLatest (MeterBridge::Tap::output, samples.data(), 1024) == 1024, "processor feeds the output tap");

    p.setPlayHead (nullptr);
    p.releaseResources();
}
}

//==============================================================================
int main()
{
    const juce::ScopedJuceInitialiser_GUI juceInit;

    testDefaults();
    testDescriptions();
    testFactoryPresets();
    testUserPresets();
    testState();
    testMeterBridge();
    testAutoReset();

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
