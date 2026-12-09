// Tests for the plug-in's plumbing around the engine: parameter defaults, descriptions, factory
// and user presets, the saved state (auto reset, preset name, older states, the editor's view),
// the editor's keys and views, the update notice (with a fake store; the real transport only on
// loopback), and the meter bridge (spectrum taps, reduction peaks, automatic loudness reset).
// Runs against the real processor. Never asks the real store: real update checks are turned off
// first thing in main().

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "Descriptions.h"
#include "LufsMaxxPresets.h"
#include "MeterBridge.h"
#include "Parameters.h"
#include "PluginEditor.h"
#include "activation/LicenceManager.h"
#include "PluginProcessor.h"
#include "presets/PresetManager.h"
#include "ui/Panels.h"
#include "update/UpdateSettings.h"
#include "update/UpdateUI.h"

#if LUFSMAXX_ACTIVATION
 #include "activation/ActivationUI.h"
#endif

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
void testEditorView()
{
    section ("editor view");
    using View = LufsMaxxProcessor::EditorView;
    using Layout = LufsMaxxProcessor::EditorLayout;
    using Editor = LufsMaxxEditor;

    // Saved and restored with the session, format 3.
    {
        LufsMaxxProcessor a;
        expect (a.getEditorView() == View::full, "the full view by default");

        a.setEditorLayout ({ View::compact, { 1170, 384 } });
        const auto block = stateOf (a);
        const auto xml = stateXml (block);
        expect (xml != nullptr && xml->getStringAttribute ("editorView") == "compact"
                && xml->getIntAttribute ("formatVersion") == 3
                && LufsMaxxProcessor::stateFormatVersion == 3, "state holds the view, format 3");

        LufsMaxxProcessor b;
        b.setStateInformation (block.getData(), (int) block.getSize());
        expect (b.getEditorLayout() == Layout { View::compact, { 1170, 384 } }, "compact view and size restored");

        a.setEditorView (View::full);
        const auto fullXml = stateXml (stateOf (a));
        expect (fullXml != nullptr && fullXml->getStringAttribute ("editorView") == "full", "full view written too");
    }

    // View and size are one value: each setter keeps the other part, a replace only lands on
    // what it expects.
    {
        LufsMaxxProcessor c;
        const Layout first { View::compact, { 780, 256 } };
        c.setEditorLayout (first);
        expect (c.getEditorLayout() == first, "view and size stored together");

        c.setEditorView (View::full);
        expect (c.getEditorSize() == juce::Point<int> (780, 256), "setting the view keeps the size");
        c.setEditorSize (0, 10);
        expect (c.getEditorSize() == juce::Point<int> (780, 256), "an empty size is ignored");
        c.setEditorView (View::compact);

        const Layout larger { View::compact, { 1170, 384 } };
        expect (c.replaceEditorLayout (first, larger) && c.getEditorLayout() == larger, "replaced while unchanged");
        expect (! c.replaceEditorLayout (first, { View::full, { 1120, 720 } }) && c.getEditorLayout() == larger,
                "not replaced after another write");
    }

    // Sessions from before the view existed, and values this build does not know, open in full.
    for (const char* attributes : { "formatVersion=\"1\" editorWidth=\"1000\" editorHeight=\"600\"",
                                    "formatVersion=\"2\" loudnessAutoReset=\"1\"",
                                    "formatVersion=\"3\" editorView=\"sideways\"" })
    {
        const auto text = juce::String ("<LufsMaxxState ") + attributes
                        + "><PARAM id=\"gain\" value=\"1\"/></LufsMaxxState>";
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (text), block);

        LufsMaxxProcessor p;
        p.setEditorView (View::compact);
        p.setStateInformation (block.getData(), (int) block.getSize());
        expect (p.getEditorView() == View::full, juce::String ("opens in full: ") + attributes);
    }

    // A view without a size keeps the current size.
    {
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (*juce::parseXML ("<LufsMaxxState formatVersion=\"3\" editorView=\"compact\"/>"), block);

        LufsMaxxProcessor p;
        p.setEditorSize (900, 500);
        p.setStateInformation (block.getData(), (int) block.getSize());
        expect (p.getEditorLayout() == Layout { View::compact, { 900, 500 } }, "a view without a size keeps the size");
    }

    // Data that is not ours leaves the view alone, like everything else.
    {
        LufsMaxxProcessor p;
        p.setEditorView (View::compact);

        const char junk[] = "not a LufsMaxx state";
        p.setStateInformation (junk, (int) sizeof (junk));

        juce::MemoryBlock other;
        juce::AudioProcessor::copyXmlToBinary (*juce::parseXML ("<SomethingElse editorView=\"full\"/>"), other);
        p.setStateInformation (other.getData(), (int) other.getSize());

        expect (p.getEditorView() == View::compact, "foreign data leaves the view alone");
    }

    // Sizes: each view has its own shape; the zoom is kept within 75 to 200 %.
    expect (Editor::sizeFor (View::full, 1.0) == juce::Point<int> (1120, 720)
            && Editor::sizeFor (View::compact, 1.0) == juce::Point<int> (780, 256), "base sizes");
    expect (Editor::sizeFor (View::compact, 1.5) == juce::Point<int> (1170, 384), "compact at 150 %");
    expect (Editor::sizeFor (View::full, 1.5) == juce::Point<int> (1680, 1080), "full at 150 %");
    expect (Editor::sizeFor (View::compact, 0.5) == juce::Point<int> (585, 192), "compact no smaller than 75 %");
    expect (Editor::sizeFor (View::full, 3.0) == juce::Point<int> (2240, 1440), "full no larger than 200 %");

    const auto zoom = Editor::zoomOf (View::compact, Editor::sizeFor (View::compact, 1.25));
    expect (zoom.has_value() && Editor::sizeFor (View::full, *zoom) == juce::Point<int> (1400, 900),
            "the same zoom in the other view");
    expect (! Editor::zoomOf (View::compact, { 1120, 720 }).has_value()
            && ! Editor::zoomOf (View::full, { 1170, 384 }).has_value()
            && ! Editor::zoomOf (View::full, { 0, 0 }).has_value(), "a size of another shape gives no zoom");

    // Fitting on the screen: a 1440 x 900 display leaves 800 under the host's frame, title and header.
    const juce::Rectangle<int> laptop { 0, 0, 1440, 900 };
    expect (Editor::hostChrome == 100, "100 pixels left for the host's window");
    expect (near ((float) Editor::fitZoom (View::full, 1.0, laptop), 1.0f), "a zoom that fits is kept");
    expect (Editor::sizeFor (View::full, Editor::fitZoom (View::full, 1.25, laptop)) == juce::Point<int> (1244, 800),
            "a zoom that does not fit becomes the largest that does");
    expect (near ((float) Editor::fitZoom (View::full, 1.5, { 0, 0, 800, 600 }), (float) Editor::minZoom),
            "never below 75 %");
    expect (near ((float) Editor::fitZoom (View::full, 2.0, {}), 2.0f), "no display known: no limit");

    // Following the processor.
    const Layout compact150 { View::compact, { 1170, 384 } };
    const Layout full100 { View::full, { 1120, 720 } };

    expect (Editor::isUpToDate (compact150, compact150, View::compact, false), "nothing to do when nothing changed");

    // A session restored while the editor is open brings its view and zoom.
    expect (! Editor::isUpToDate (compact150, full100, View::full, false), "a restore is noticed");
    auto next = Editor::nextShown (compact150, false, 1.0, laptop);
    expect (next.view == View::compact && near ((float) next.zoom, 1.5f), "a restore while open changes view and zoom");

    // An overlay over compact: the full view, at the chosen zoom if it fits on the screen.
    expect (! Editor::isUpToDate (compact150, compact150, View::compact, true), "an overlay needs the full view");
    next = Editor::nextShown (compact150, true, 1.5, laptop);
    expect (next.view == View::full && Editor::sizeFor (View::full, next.zoom) == juce::Point<int> (1244, 800),
            "an overlay gets the full view, fitted to the screen");
    next = Editor::nextShown (compact150, true, 1.5, {});
    expect (next.view == View::full && near ((float) next.zoom, 1.5f), "an overlay keeps the zoom when it fits");

    // While the overlay is up nothing flaps; when it goes, compact comes back at the chosen zoom.
    expect (Editor::isUpToDate (compact150, compact150, View::full, true), "steady while the overlay is up");
    expect (! Editor::isUpToDate (compact150, compact150, View::full, false), "the overlay gone is noticed");
    next = Editor::nextShown (compact150, false, 1.1667, laptop);
    expect (next.view == View::compact && near ((float) next.zoom, 1.5f), "back to compact at the chosen zoom");

    // An older session's size (another shape) keeps the zoom in use, if the view fits on the screen at it.
    next = Editor::nextShown ({ View::full, { 1000, 600 } }, false, 1.25, {});
    expect (next.view == View::full && near ((float) next.zoom, 1.25f), "an old size keeps the zoom in use");
    next = Editor::nextShown ({ View::full, { 1000, 600 } }, false, 1.25, laptop);
    expect (next.view == View::full && Editor::sizeFor (View::full, next.zoom) == juce::Point<int> (1244, 800),
            "an old size: the zoom in use, fitted to the screen");

    // A state without a size (old, or saved before the editor was opened) restored while compact
    // is open at 149 %: the full view comes back fitted to the screen, not at the compact zoom.
    const juce::Rectangle<int> screen { 0, 0, 1600, 1000 };
    next = Editor::nextShown ({ View::full, { 1160, 381 } }, false, 1.4875, screen);
    expect (next.view == View::full && Editor::sizeFor (View::full, next.zoom).y <= screen.getHeight() - Editor::hostChrome,
            "no size of its own: the full view fits on the screen");
}

//==============================================================================
/** Every component of type T under `root`. */
template <typename T>
std::vector<T*> findAll (juce::Component& root)
{
    std::vector<T*> found;

    for (auto* child : root.getChildren())
    {
        if (auto* match = dynamic_cast<T*> (child))
            found.push_back (match);

        for (auto* deeper : findAll<T> (*child))
            found.push_back (deeper);
    }

    return found;
}

/** Lets the editor's timer run once, as the message loop would. */
void tick()
{
    juce::Thread::sleep (40);   // longer than the timer's 25 ms
    juce::Timer::callPendingTimersSynchronously();
}

/** Counts the change gestures of a parameter. */
struct GestureCounter final : juce::AudioProcessorParameter::Listener
{
    int begins = 0, ends = 0;

    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int, bool starting) override   { ++(starting ? begins : ends); }
};

/** The editor itself, built the way a host builds it, in both views. No display is needed: with
    none, nothing is fitted to a screen (with one, the checks still hold). */
void testEditor()
{
    section ("editor");
    using View = LufsMaxxProcessor::EditorView;
    using Layout = LufsMaxxProcessor::EditorLayout;
    using Editor = LufsMaxxEditor;

    LufsMaxxProcessor p;
    p.licence.reset();   // as in a build without activation: no key-entry screen over the editor

    // Every on/off key of both views flips its parameter when pressed, and back.
    for (const auto view : { View::compact, View::full })
    {
        const juce::String name (view == View::compact ? "compact" : "full");
        p.setEditorLayout ({ view, Editor::sizeFor (view, 1.0) });
        Editor editor (p);

        const auto toggles = findAll<ui::ParamToggle> (editor);
        expect (toggles.size() == 9, name + ": nine on/off keys");

        for (auto* toggle : toggles)
        {
            auto& parameter = toggle->getParameter();
            const auto handler = static_cast<juce::Component&> (*toggle).createAccessibilityHandler();
            const auto press = [&handler] { return handler != nullptr && handler->getActions().invoke (juce::AccessibilityActionType::toggle); };

            const auto before = parameter.getValue() >= 0.5f;
            const auto flipped = press() && (parameter.getValue() >= 0.5f) != before;
            const auto back = press() && (parameter.getValue() >= 0.5f) == before;
            expect (toggle->getClickingTogglesState() && flipped && back,
                    name + ": " + parameter.getName (64) + " switches on a click and back");
        }
    }

    // Compact: its own size and limits; an overlay shows the full view; when it goes, compact comes back.
    {
        p.setEditorLayout ({ View::compact, { 780, 256 } });
        Editor editor (p);
        auto* limits = editor.getConstrainer();

        const auto isCompactAt100 = [&]
        {
            return editor.getWidth() == 780 && editor.getHeight() == 256
                && limits->getMinimumWidth() == 585 && limits->getMaximumWidth() == 1560
                && std::abs (limits->getFixedAspectRatio() - 780.0 / 256.0) < 1.0e-9;
        };

        expect (isCompactAt100(), "opens in the saved compact view, 75 to 200 % in its own shape");

        auto extra = std::make_unique<juce::Component>();
        auto* extraSeen = extra.get();
        editor.setAboutExtra (std::move (extra));

        editor.setOverlay (std::make_unique<juce::Component>());
        expect (editor.getOverlay() != nullptr && Editor::zoomOf (View::full, { editor.getWidth(), editor.getHeight() }).has_value()
                && std::abs (limits->getFixedAspectRatio() - 1120.0 / 720.0) < 1.0e-9, "an overlay shows the full view");
        expect (p.getEditorLayout() == Layout { View::compact, { 780, 256 } }, "the overlay leaves the chosen view and size alone");
        expect (editor.isParentOf (extraSeen), "the About section goes along to the full view");

        editor.setOverlay (nullptr);
        expect (editor.getOverlay() == nullptr && isCompactAt100(), "the overlay gone: compact at its zoom again");
        expect (editor.isParentOf (extraSeen), "and the About section with it");

        // The view key: to full and back, at the same zoom, saved with the session.
        const auto viewKey = [&editor] (const juce::String& title) -> ui::IconKey*
        {
            for (auto* key : findAll<ui::IconKey> (editor))
                if (key->getTitle() == title)
                    return key;

            return nullptr;
        };

        if (auto* toFull = viewKey ("Full view"); toFull != nullptr && toFull->onClick != nullptr)
            toFull->onClick();

        expect (p.getEditorView() == View::full && Editor::zoomOf (View::full, { editor.getWidth(), editor.getHeight() }).has_value(),
                "the view key switches to the full view");

        if (auto* toCompact = viewKey ("Compact view"); toCompact != nullptr && toCompact->onClick != nullptr)
            toCompact->onClick();

        expect (p.getEditorLayout() == Layout { View::compact, { 780, 256 } } && isCompactAt100(),
                "and back to compact at the zoom it had");
    }

    // Sessions restored while the editor is open, through the real path: setStateInformation,
    // then the editor's timer (rebuild, limits, setSize).
    const auto stateFor = [&p] (const Layout& layout)
    {
        p.setEditorLayout (layout);
        return stateOf (p);
    };

    const auto restore = [&p] (const juce::MemoryBlock& block)
    {
        p.setStateInformation (block.getData(), (int) block.getSize());
    };

    const auto fromXml = [] (const char* text)
    {
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (text), block);
        return block;
    };

    const auto sizeOf = [] (const Editor& editor) { return juce::Point<int> (editor.getWidth(), editor.getHeight()); };

    const auto full125 = stateFor ({ View::full, { 1400, 900 } });
    const auto compact150 = stateFor ({ View::compact, { 1170, 384 } });

    {
        Editor editor (p);
        expect (sizeOf (editor) == juce::Point<int> (1170, 384), "restore: opens in compact at 150 %");

        restore (full125);
        tick();
        tick();
        expect (sizeOf (editor) == juce::Point<int> (1400, 900) && p.getEditorLayout() == Layout { View::full, { 1400, 900 } },
                "a full 125 % session restored while open: the full view at 125 %");

        restore (compact150);
        tick();
        expect (sizeOf (editor) == juce::Point<int> (1170, 384), "and a compact one: compact at 150 %");

        // A session from before the view existed opens in the full view, at its own size.
        restore (fromXml ("<LufsMaxxState formatVersion=\"2\" editorWidth=\"1120\" editorHeight=\"720\"/>"));
        tick();
        expect (p.getEditorView() == View::full && sizeOf (editor) == juce::Point<int> (1120, 720),
                "an old session restored while open: the full view");

        // One without a size: the full view, in its own shape (fitted to the screen when there is one).
        restore (compact150);
        tick();
        restore (fromXml ("<LufsMaxxState formatVersion=\"2\"/>"));
        tick();
        expect (p.getEditorView() == View::full && Editor::zoomOf (View::full, sizeOf (editor)).has_value()
                && p.getEditorLayout().size == sizeOf (editor), "an old session without a size: the full view, its size stored");

        // A prompt is open: a restore that changes the view waits for it, so it is not dropped unanswered.
        restore (compact150);
        tick();
        auto prompts = findAll<ui::PromptPanel> (editor);
        expect (prompts.size() == 1, "one prompt panel");

        if (prompts.size() == 1)
        {
            prompts.front()->setVisible (true);   // as showMessage() does; its focus grab needs a window on screen
            restore (full125);
            tick();
            expect (sizeOf (editor) == juce::Point<int> (1170, 384) && prompts.front()->isVisible(),
                    "a restore that changes the view waits while a prompt is open");

            prompts.front()->setVisible (false);
            tick();
            expect (sizeOf (editor) == juce::Point<int> (1400, 900), "and follows when it closes");
        }
    }

    // An overlay is up: a compact session restored under it keeps the full view and the chosen layout.
    {
        p.setEditorLayout ({ View::compact, { 780, 256 } });
        Editor editor (p);
        editor.setOverlay (std::make_unique<juce::Component>());

        restore (compact150);
        tick();
        expect (editor.getOverlay() != nullptr && Editor::zoomOf (View::full, sizeOf (editor)).has_value(),
                "a compact session restored under an overlay: still the full view");
        expect (p.getEditorLayout() == Layout { View::compact, { 1170, 384 } }, "the processor keeps the restored layout");

        editor.setOverlay (nullptr);
        expect (sizeOf (editor) == juce::Point<int> (1170, 384), "the overlay gone: compact at the restored 150 %");
    }

    // A drag cut by a view switch: the slider being dragged closes its gesture, so the host does not wait for its end.
    {
        p.setEditorLayout ({ View::compact, { 780, 256 } });
        GestureCounter counter;
        auto& gain = param (p, params::id::gain);
        gain.addListener (&counter);

        {
            Editor editor (p);
            ui::ParamSlider* slider = nullptr;

            for (auto* s : findAll<ui::ParamSlider> (editor))
                if (&s->getParameter() == &gain)
                    slider = s;

            expect (slider != nullptr, "the Gain knob is there");

            if (slider != nullptr)
            {
                gain.beginChangeGesture();   // what the attachment does when a drag starts
                slider->startedDragging();
                restore (full125);
                tick();   // the switch: the compact Content is retired
                tick();   // and deleted
            }
        }

        gain.removeListener (&counter);
        expect (counter.begins == 1 && counter.ends == 1, "a drag cut by a view switch ends its gesture");
    }
}

//==============================================================================
// The update notice

const update::Notice plainNotice { "0.10.2", "LufsMaxx 0.10.2 is available", "https://www.example.invalid/lufsmaxx", false };

/** The visible update notices in `editor`. */
std::vector<update::NoticeBar*> visibleNotices (juce::Component& editor)
{
    std::vector<update::NoticeBar*> shown;

    for (auto* bar : findAll<update::NoticeBar> (editor))
        if (bar->isVisible())
            shown.push_back (bar);

    return shown;
}

template <typename T>
T* findIn (juce::Component& root, const juce::String& title = {})
{
    for (auto* c : findAll<T> (root))
        if (title.isEmpty() || c->getTitle() == title)
            return c;

    return nullptr;
}

/** The notice's visible boxes in its parent's coordinates: the text, a visible Download key
    (without its shadow margin) and the x's whole box. */
std::vector<juce::Rectangle<int>> noticeBoxes (update::NoticeBar& bar)
{
    std::vector<juce::Rectangle<int>> boxes { bar.getTextArea() + bar.getPosition() };

    for (auto* key : findAll<ui::KeyButton> (bar))
        if (key->isVisible())
            boxes.push_back (key->getBounds().reduced (ember::keyMargin) + bar.getPosition());

    for (auto* glyph : findAll<ui::GlyphButton> (bar))
        boxes.push_back (glyph->getBounds() + bar.getPosition());

    return boxes;
}

/** The notice in the editor's header of both views: where it sits, what it shows, its keys, the
    packing, the overlay rule, server messages and view switches. The editor is told the notice
    directly. */
void testUpdateNotice()
{
    section ("update notice");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    // Nothing here may build the real checker: real checks are off in this program.
    expect (! update::checksEnabled(), "update checks are off in this test program");
    expect (! update::pluginConfig().enabled, "the plug-in's own checker config is off too");

    LufsMaxxProcessor p;
    p.licence.reset();   // no key-entry screen over the editor

    const auto& url = plainNotice.url;
    const auto longMessage = update::cleanMessage (juce::String (
        "LufsMaxx 0.10.2 adds a fifth Style, a faster Response range and fixes a crash when closing the plug-in "
        "in some hosts. Please update."));
    const update::Notice noLink { "0.10.2", "LufsMaxx 0.10.2 is available", {}, false };
    const update::Notice ver10 { "10.10.10.1", "LufsMaxx 10.10.10.1 is available", url, false };
    const update::Notice longNotice { "0.10.2", longMessage, url, true };
    const update::Notice shortNotice { "0.10.2", "LufsMaxx 0.10.2 is out", url, true };
    const update::Notice oneLongWord { "0.10.2", "Supercalifragilisticexpialidociouslyimproved release", url, true };
    const update::Notice ver11Message { "10.10.10.10", "Version 10.10.10.10 adds a fifth Style and fixes a crash, please update", url, true };
    const update::Notice ver11 { "10.10.10.10", "LufsMaxx 10.10.10.10 is available", url, false };
    const update::Notice ver39 { "999999999.999999999.999999999.999999999",
                                 "LufsMaxx 999999999.999999999.999999999.999999999 is available", url, false };

    expect (longMessage.length() > 120 && longMessage.endsWith ("Please update."),
            "the 132-character message is kept whole (the hover help shows it all): \"" + longMessage.getLastCharacters (20) + "\"");

    for (const auto view : { View::full, View::compact })
    {
        const auto compact = view == View::compact;
        const juce::String name (compact ? "compact: " : "full: ");
        const auto expectedBounds = compact ? juce::Rectangle<int> { 98, 0, 176, 32 } : juce::Rectangle<int> { 140, 0, 248, 40 };
        const auto& layout = update::NoticeBar::layoutFor (compact);

        p.setEditorLayout ({ view, Editor::sizeFor (view, 1.0) });
        Editor editor (p);
        expect (visibleNotices (editor).empty() && ! editor.getUpdateNotice().has_value(), name + "no notice at first");

        editor.setUpdateNotice (plainNotice);
        auto shown = visibleNotices (editor);
        expect (shown.size() == 1, name + "one notice shows");

        if (shown.size() != 1)
            continue;

        auto* bar = shown.front();
        auto* content = bar->getParentComponent();
        expect (bar->getBounds() == expectedBounds && (compact ? update::NoticeBar::compactBounds : update::NoticeBar::fullBounds) == expectedBounds,
                name + "the bounds of the table");
        expect (bar->getRight() <= (compact ? 274 : 388), name + "ends at " + juce::String (bar->getRight()));
        expect (bar->getTextSize() >= 8.0f && bar->getNumberSize() >= 8.0f, name + "the text is 8 pt or more");
        expect (layout.textX - layout.lampCentre.x >= 8.0f, name + "the text starts 8 or more right of the lamp's centre (its glow stays clear)");

        // The keys: Download a TextKey (full) or an IconKey (compact), both named "Download"; the
        // dismiss x a flat GlyphButton named "Dismiss".
        auto* download = findIn<ui::KeyButton> (*bar, "Download");
        auto* dismiss = findIn<ui::GlyphButton> (*bar, "Dismiss");
        expect (download != nullptr && (compact ? dynamic_cast<ui::IconKey*> (download) != nullptr : dynamic_cast<ui::TextKey*> (download) != nullptr),
                name + (compact ? "Download is an IconKey" : "Download is a TextKey"));
        expect (dismiss != nullptr && findIn<ui::KeyButton> (*bar, "Dismiss") == nullptr, name + "the x is a GlyphButton, no key");

        if (download == nullptr || dismiss == nullptr)
            continue;

        // It covers nothing, and stays clear of the preset group's first key ("<").
        auto overlaps = 0;

        for (auto* key : findAll<ui::KeyButton> (*content))
        {
            if (bar->isParentOf (key))
                continue;

            const auto area = content->getLocalArea (key, key->getLocalBounds().reduced (ember::keyMargin));

            for (const auto& mine : noticeBoxes (*bar))
                if (mine.intersects (area))
                    ++overlaps;
        }

        for (auto* display : findAll<ui::PresetDisplay> (*content))
            for (const auto& mine : noticeBoxes (*bar))
                if (mine.intersects (content->getLocalArea (display, display->getLocalBounds())))
                    ++overlaps;

        expect (overlaps == 0, name + "covers no other control");

        if (auto* previous = findIn<ui::IconKey> (*content, "Previous preset"))
        {
            const auto previousKey = content->getLocalArea (previous, previous->getLocalBounds().reduced (ember::keyMargin));
            auto touching = 0;

            for (auto* child : bar->getChildren())
                if ((child->getBounds() + bar->getPosition()).intersects (previousKey))
                    ++touching;

            expect (touching == 0 && bar->getRight() <= previousKey.getX(), name + "no part of the notice reaches the \"<\" key");
        }

        /** The rules every line obeys: the text box exactly as wide as the text, the keys packed
            after it, the x inside the bar, the whole text in the hover help. */
        const auto checkLayout = [&] (update::NoticeBar& b, const update::Notice& n, const juce::String& what)
        {
            const auto withDownload = n.url.isNotEmpty();
            const auto text = b.getTextArea();
            auto* d = findIn<ui::KeyButton> (b, "Download");
            auto* x = findIn<ui::GlyphButton> (b, "Dismiss");

            expect (text.getWidth() == (int) std::ceil (b.getShownWidth()), what + ": the text box is as wide as the text ("
                                                                             + juce::String (b.getShownWidth(), 2) + ")");
            expect (b.getShownWidth() <= (float) b.maxTextWidth (withDownload), what + ": the text fits ("
                                                                                + juce::String (b.getShownWidth(), 1) + " of "
                                                                                + juce::String (b.maxTextWidth (withDownload)) + ")");
            expect (b.isDownloadShown() == withDownload && d != nullptr && d->isVisible() == withDownload,
                    what + (withDownload ? ": Download shows" : ": no Download"));

            if (d == nullptr || x == nullptr)
                return;

            if (withDownload)
            {
                const auto key = d->getBounds().reduced (ember::keyMargin);
                expect (key.getX() == text.getRight() + layout.gapText && key.getWidth() == layout.downloadKey.getWidth()
                            && key.getY() == layout.downloadKey.getY() && key.getHeight() == layout.downloadKey.getHeight(),
                        what + ": Download packed after the text");
                expect (x->getX() == key.getRight() + layout.gapKeys, what + ": the x packed after Download");
            }
            else
            {
                expect (x->getX() == text.getRight() + layout.gapNoDownload, what + ": the x packed after the text ("
                                                                             + juce::String (layout.gapNoDownload) + ")");
            }

            expect (x->getBounds().withX (0) == layout.closeBox.withX (0) && x->getRight() <= b.getWidth(),
                    what + ": the x's box, inside the bar");
            expect (! b.hitTest (x->getRight() + 4, x->getBounds().getCentreY()), what + ": right of the x lets clicks through");
            expect (b.getTooltip().contains (n.text), what + ": the whole text is in the hover help");
        };

        expect (bar->getShownText() == "LufsMaxx 0.10.2 is available" && juce::exactlyEqual (bar->getSqueeze(), 1.0f) && bar->getShownVersion() == "0.10.2",
                name + "newer: \"" + bar->getShownText() + "\", not squeezed, the version in DM Mono");
        checkLayout (*bar, plainNotice, name + "newer");

        // Download and dismiss. The dismiss handler empties the editor's notice before it reads
        // the one it was given: it must have been handed a copy.
        juce::StringArray opened;
        editor.onUpdateDownload = [&opened] (const update::Notice& n) { opened.add (n.url); };
        download->onClick();
        expect (opened == juce::StringArray { plainNotice.url }, name + "Download hands over the notice's URL once");
        expect (visibleNotices (editor).size() == 1, name + "the notice stays after Download");

        juce::String dismissed;
        editor.onUpdateDismiss = [&editor, &dismissed] (const update::Notice& n)
        {
            editor.setUpdateNotice ({});
            dismissed = n.version;
        };
        dismiss->onClick();
        expect (dismissed == "0.10.2" && visibleNotices (editor).empty(), name + "Dismiss hands over the version and the notice goes");
        editor.onUpdateDownload = nullptr;
        editor.onUpdateDismiss = nullptr;

        // Hidden under an overlay, back when it goes (in the chosen view).
        editor.setUpdateNotice (plainNotice);
        editor.setOverlay (std::make_unique<juce::Component>());
        expect (visibleNotices (editor).empty(), name + "hidden while an overlay is up");
        editor.setOverlay (nullptr);
        shown = visibleNotices (editor);
        expect (shown.size() == 1 && shown.front()->getBounds() == expectedBounds, name + "back when the overlay goes");

        // Every kind of line.
        const auto showNotice = [&] (const update::Notice& n) -> update::NoticeBar*
        {
            editor.setUpdateNotice (n);
            const auto bars = visibleNotices (editor);
            expect (bars.size() == 1, name + "one notice for \"" + n.text + "\"");
            return bars.size() == 1 ? bars.front() : nullptr;
        };

        /** True if `line` is a start of `message` that ends at a word end, plus the ellipsis. */
        const auto isWordCut = [] (const juce::String& line, const juce::String& message)
        {
            if (! line.endsWith (update::ellipsis))
                return false;

            const auto start = line.dropLastCharacters (update::ellipsis.length());
            const auto next = message[start.length()];
            return start.isNotEmpty() && message.startsWith (start) && start.length() < message.length()
                   && (next == ' ' || juce::String (",;:.-").containsChar (next)) && ! juce::String (" ,;:.-").containsChar (start.getLastCharacter());
        };

        if (auto* b = showNotice (noLink))
        {
            expect (b->getShownText() == "LufsMaxx 0.10.2 is available" && ! b->isDownloadShown(), name + "no installer link: no Download");
            checkLayout (*b, noLink, name + "no installer link");
            auto* x = findIn<ui::GlyphButton> (*b, "Dismiss");
            expect (x != nullptr && x->getX() == b->getTextArea().getRight() + (compact ? 5 : 6), name + "the x 6 (compact 5) after the text");
        }

        if (auto* b = showNotice (ver10))
        {
            const auto what = name + "a 10-character version: \"" + b->getShownText() + "\" at " + juce::String (b->getSqueeze(), 3);
            expect (b->getShownText() == ver10.text && b->getSqueeze() >= 0.85f && b->getSqueeze() < 1.0f && b->getShownVersion() == "10.10.10.1", what);
            checkLayout (*b, ver10, name + "a 10-character version");
        }

        if (auto* b = showNotice (longNotice))
        {
            expect (isWordCut (b->getShownText(), longMessage) && juce::exactlyEqual (b->getSqueeze(), 1.0f),
                    name + "a long message is cut at a word end: \"" + b->getShownText() + "\"");
            checkLayout (*b, longNotice, name + "a long message");
        }

        if (auto* b = showNotice (shortNotice))
        {
            expect (b->getShownText() == shortNotice.text && b->getShownVersion() == "0.10.2", name + "a short message, whole: \"" + b->getShownText() + "\"");
            checkLayout (*b, shortNotice, name + "a short message");
        }

        if (auto* b = showNotice (oneLongWord))
        {
            expect (b->getShownText() == "LufsMaxx 0.10.2 is available", name + "a first word that does not fit: the built sentence, \"" + b->getShownText() + "\"");
            checkLayout (*b, oneLongWord, name + "a first word that does not fit");
        }

        if (auto* b = showNotice (ver11))
        {
            // Full: the sentence fits at a squeeze of 0.85 or more. Compact: it does not, so the line
            // drops the product name. Either way the version shows whole, and the hover help holds
            // the whole sentence.
            const auto text = b->getShownText();
            const auto what = name + "an 11-character version, no message: \"" + text + "\" at " + juce::String (b->getSqueeze(), 3);
            expect ((text == ver11.text || text == "10.10.10.10 is available") && b->getShownVersion() == "10.10.10.10"
                        && b->getSqueeze() >= 0.85f, what);
            expect (compact ? text == "10.10.10.10 is available" : text == ver11.text, what + " (full: the sentence; compact: without the name)");
            checkLayout (*b, ver11, name + "an 11-character version");
        }

        if (auto* b = showNotice (ver39))
        {
            // Too long for any line: the version-first line with the version cut at its end (never
            // after a dot) and an ellipsis, so it fits the widest text box; the version's start is
            // still in DM Mono, and the hover help has it all.
            const auto box = b->getTextArea();
            const auto text = b->getShownText();
            const auto start = b->getShownVersion();
            auto* x = findIn<ui::GlyphButton> (*b, "Dismiss");
            expect (start.length() >= 8 && ver39.version.startsWith (start) && ! start.endsWithChar ('.')
                        && text == start + update::ellipsis + " is available" && b->getSqueeze() >= 0.85f
                        && b->getShownWidth() <= (float) b->maxTextWidth (true) && box.getWidth() <= b->maxTextWidth (true),
                    name + "a 39-character version: \"" + text + "\" (" + juce::String (b->getShownWidth(), 1) + " wide, box "
                        + juce::String (box.getWidth()) + ")");
            expect (x != nullptr && x->getRight() <= b->getWidth() && b->getTooltip().contains (ver39.text),
                    name + "a 39-character version: the x inside the bar, the whole sentence in the hover help");
        }

        if (auto* b = showNotice (ver11Message))
        {
            expect (isWordCut (b->getShownText(), ver11Message.text) && juce::exactlyEqual (b->getSqueeze(), 1.0f),
                    name + "an 11-character version with a long message: \"" + b->getShownText() + "\"");
            checkLayout (*b, ver11Message, name + "an 11-character version with a message");
        }

        // A view switch with a notice up: the other view's header shows it too.
        editor.setUpdateNotice (plainNotice);

        if (auto* viewKey = findIn<ui::IconKey> (editor, compact ? "Full view" : "Compact view"); viewKey != nullptr && viewKey->onClick != nullptr)
            viewKey->onClick();

        shown = visibleNotices (editor);
        const auto otherBounds = compact ? update::NoticeBar::fullBounds : update::NoticeBar::compactBounds;
        expect (shown.size() == 1 && shown.front()->getBounds() == otherBounds && editor.getUpdateNotice() == plainNotice,
                name + "a view switch keeps the notice");
    }
}

/** Where the notice takes the mouse: the whole x box (routed as a real click is), a Download key
    without its shadow margin, nothing right of the x. Both views, with and without Download. */
void testNoticeHit()
{
    section ("update notice: where it takes the mouse");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    LufsMaxxProcessor p;
    p.licence.reset();

    for (const auto view : { View::full, View::compact })
    {
        for (const auto withDownload : { true, false })
        {
            const auto compact = view == View::compact;
            const juce::String name = juce::String (compact ? "compact" : "full") + (withDownload ? ", with Download: " : ", no Download: ");
            p.setEditorLayout ({ view, Editor::sizeFor (view, 1.0) });
            Editor editor (p);
            editor.setUpdateNotice (update::Notice { "0.10.2", "LufsMaxx 0.10.2 is available", withDownload ? plainNotice.url : juce::String(), false });

            const auto shown = visibleNotices (editor);
            auto* bar = shown.size() == 1 ? shown.front() : nullptr;
            auto* x = bar != nullptr ? findIn<ui::GlyphButton> (*bar, "Dismiss") : nullptr;
            auto* download = bar != nullptr ? findIn<ui::KeyButton> (*bar, "Download") : nullptr;
            expect (x != nullptr && download != nullptr && download->isVisible() == withDownload, name + "the notice and its keys");

            if (x == nullptr || download == nullptr)
                continue;

            auto dismissals = 0;
            editor.onUpdateDismiss = [&dismissals] (const update::Notice&) { ++dismissals; };

            const auto box = x->getBounds();
            const juce::Point<int> points[] = { box.getCentre(), box.getTopLeft() + juce::Point<int> (1, 1),
                                                { box.getRight() - 2, box.getY() + 1 }, { box.getX() + 1, box.getBottom() - 2 },
                                                box.getBottomRight() - juce::Point<int> (2, 2) };

            for (const auto& point : points)
            {
                const auto where = name + "(" + point.toString() + ")";
                expect (bar->hitTest (point.x, point.y), where + ": the bar takes the click");

                auto* target = bar->getComponentAt (point);
                expect (target == x, where + ": it reaches the x");

                if (auto* button = dynamic_cast<juce::Button*> (target); button != nullptr && button->onClick != nullptr)
                {
                    const auto before = dismissals;
                    button->onClick();
                    expect (dismissals == before + 1, where + ": the editor's onUpdateDismiss once");
                }
            }

            if (withDownload)
            {
                const auto key = download->getBounds().reduced (ember::keyMargin);
                expect (bar->hitTest (key.getCentreX(), key.getCentreY()), name + "Download's centre takes the click");
                expect (! bar->hitTest (key.getCentreX(), key.getBottom() + 2), name + "Download's shadow margin does not");
            }

            expect (! bar->hitTest (x->getRight() + 4, box.getCentreY()), name + "right of the x lets clicks through");
            expect (x->getMouseCursor() == juce::MouseCursor::PointingHandCursor, name + "the x has the pointing hand");
            editor.onUpdateDismiss = nullptr;
        }
    }
}

//==============================================================================
/** The key JUCE gives the keyboard focus to when the mouse clicks `clicked`, or nullptr (the
    focus stays where it was): the steps of Component::grabKeyboardFocusInternal in JUCE 9 for a
    click (focusChangedByMouseClick), with nothing focused before. The tests run with no display,
    where nothing is on screen and JUCE moves no focus at all, so the walk is done here. */
juce::Component* focusForClick (juce::Component& clicked)
{
    for (auto* c = &clicked; c != nullptr; c = c->getParentComponent())
    {
        if (! c->getMouseClickGrabsKeyboardFocus())
            return nullptr;   // the walk stops here

        if (c->getWantsKeyboardFocus() && c->isEnabled())
            return c;

        if (auto traverser = c->createKeyboardFocusTraverser())
            if (auto* key = traverser->getDefaultComponent (c))
                return key->getMouseClickGrabsKeyboardFocus() ? key : nullptr;
    }

    return nullptr;
}

/** The same walk for a focus change that is not a click: `from->grabKeyboardFocus()`. JUCE does
    that for the parent of a focused component that is hidden (the notice after a dismissal), and
    for a window's top component when the window gets the focus. */
juce::Component* focusForGrab (juce::Component& from)
{
    for (auto* c = &from; c != nullptr; c = c->getParentComponent())
    {
        if (c->getWantsKeyboardFocus() && (c->isEnabled() || c->getParentComponent() == nullptr))
            return c;

        if (auto traverser = c->createKeyboardFocusTraverser())
            if (auto* key = traverser->getDefaultComponent (c))
                return key;
    }

    return nullptr;
}

/** A click never gives the keyboard focus to a key the user did not click: not to the update
    notice's Download or x (the first keys in focus order, at y 0), not to "<". So a later Return
    never opens the download, dismisses the version, or loads another preset. */
void testClickFocus()
{
    section ("keyboard focus: a click gives it to no key the user did not click");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    LufsMaxxProcessor p;
    p.licence.reset();

    for (const auto view : { View::full, View::compact })
    {
        for (const auto withDownload : { true, false })
        {
            const auto compact = view == View::compact;
            const juce::String name = juce::String (compact ? "compact" : "full") + (withDownload ? ", with Download: " : ", no Download: ");
            p.setEditorLayout ({ view, Editor::sizeFor (view, 1.0) });
            Editor editor (p);
            juce::Component host;   // stands in for a host's window, which takes no focus itself
            host.addAndMakeVisible (editor);
            editor.setUpdateNotice (update::Notice { "0.10.2", "LufsMaxx 0.10.2 is available", withDownload ? plainNotice.url : juce::String(), false });

            const auto shown = visibleNotices (editor);
            auto* bar = shown.size() == 1 ? shown.front() : nullptr;
            auto* x = bar != nullptr ? findIn<ui::GlyphButton> (*bar, "Dismiss") : nullptr;
            auto* download = bar != nullptr ? findIn<ui::KeyButton> (*bar, "Download") : nullptr;
            auto* content = bar != nullptr ? bar->getParentComponent() : nullptr;
            auto* previous = findIn<ui::IconKey> (editor, "Previous preset");
            auto* gain = findIn<ui::ParamSlider> (editor, "Gain");
            expect (x != nullptr && download != nullptr && content != nullptr && previous != nullptr && gain != nullptr,
                    name + "the notice, its keys, \"<\" and the Gain knob");

            if (x == nullptr || download == nullptr || content == nullptr || previous == nullptr || gain == nullptr)
                continue;

            const auto isNoticeKey = [&] (juce::Component* c) { return c == x || c == download; };

            // Download in the lamp's light; the header's keys (Save preset's arrow into a tray
            // among them) keep the grey key text.
            auto* save = findIn<ui::IconKey> (editor, "Save preset");
            expect (download->getInkColour() == std::optional<juce::Colour> (ember::col::lit)
                        && save != nullptr && ! save->getInkColour().has_value() && ! previous->getInkColour().has_value(),
                    name + "Download is lit; Save preset and \"<\" are not");

            // Tab still reaches every key, the notice's first (they sit at y 0).
            auto tab = editor.createKeyboardFocusTraverser();
            const auto all = tab->getAllComponents (&editor);
            const auto has = [&all] (juce::Component* c) { return std::find (all.begin(), all.end(), c) != all.end(); };
            expect (editor.isKeyboardFocusContainer() && has (x) && has (previous) && has (download) == withDownload
                        && ! all.empty() && isNoticeKey (all.front()) && tab->getNextComponent (previous) != nullptr,
                    name + "Tab reaches the notice's keys (first) and the header's (" + juce::String ((int) all.size()) + " keys)");

            // Then the header left to right: the preset display between "<" and ">", not after
            // Bypass (the keys' shadow margins start above it, and JUCE sorts by top edge).
            {
                const juce::StringArray header { "Previous preset", "Preset", "Next preset", "Save preset", "Delta",
                                                 compact ? "Full view" : "Compact view", "About", "Bypass" };
                juce::StringArray walked;

                for (auto* c : all)
                    if (! isNoticeKey (c) && c->getWantsKeyboardFocus() && walked.size() < header.size())
                        walked.add (c->getTitle().upToFirstOccurrenceOf (" and settings", false, false));

                expect (walked == header, name + "Tab walks the header left to right (" + walked.joinIntoString (", ") + ")");
            }

            // Before this fix a click on a part that takes no focus gave it to the first key in
            // focus order: the notice's (Return then opened the download or dismissed).
            expect (focusForClick (*content) == nullptr && focusForClick (editor) == nullptr, name + "a click on the background: no key");
            expect (focusForClick (*bar) == nullptr, name + "a click on the notice's text: no key");
            const auto* afterKnob = focusForClick (*gain);
            expect (afterKnob == nullptr || afterKnob == gain, name + "a click on the Gain knob: no key");
            expect (focusForClick (*x) == nullptr && focusForClick (*download) == nullptr,
                    name + "a click on Download or the x takes no focus (it would show a ring, and Return would press it)");
            const auto* afterPrevious = focusForClick (*previous);
            expect (afterPrevious == nullptr || afterPrevious == previous, name + "a click on \"<\": at most \"<\" itself");

            // No component of the editor names a default key, so no notice key is ever the
            // default focus target, from anywhere.
            auto defaults = 0;

            for (auto* c : findAll<juce::Component> (editor))
                if (auto traverser = c->createKeyboardFocusTraverser())
                    if (isNoticeKey (traverser->getDefaultComponent (c)))
                        ++defaults;

            expect (defaults == 0 && ! isNoticeKey (tab->getDefaultComponent (&editor)), name + "the notice's keys are never the default focus target");

            // The window gets the focus: the host window's traverser does not look inside the editor.
            expect (focusForGrab (host) == nullptr, name + "the window gets the focus: no key in the editor takes it");

            // A dismissal hides the bar. JUCE then asks the bar's parent for a key to focus: none,
            // so no header key ("<") has the focus and Return goes to the host.
            editor.onUpdateDismiss = [&editor] (const update::Notice&) { editor.setUpdateNotice (std::nullopt); };

            if (x->onClick != nullptr)
                x->onClick();

            expect (! bar->isVisible() && ! editor.getUpdateNotice().has_value(), name + "the x dismisses: the notice goes");
            expect (focusForGrab (*content) == nullptr, name + "after the dismissal no header key gets the focus");
            expect (! previous->hasKeyboardFocus (false), name + "\"<\" does not have it");

            editor.onUpdateDismiss = nullptr;
            host.removeChildComponent (&editor);
        }
    }
}

//==============================================================================
/** A dialog closed with the mouse gives the keyboard focus back to no key (a later Return goes
    to the host); closed from the keyboard, it gives it back to the gear key or the preset
    display. The panels report which it was; the editor acts on it. */
void testPanelCloseFocus()
{
    section ("dialogs: only a keyboard close hands the focus back");
    const juce::ModifierKeys mouse (juce::ModifierKeys::leftButtonModifier), keyboard;

    // What sendClickMessage does for a click: clicked (modifiers), then onClick.
    const auto press = [] (juce::Button& b, juce::ModifierKeys mods)
    {
        if (auto* flat = dynamic_cast<ui::FlatButton*> (&b))
            flat->clicked (mods);

        if (b.onClick != nullptr)
            b.onClick();
    };

    {
        ui::AboutPanel about;
        about.setBounds (0, 0, 1120, 720);
        auto closes = 0;
        about.onClose = [&closes] { ++closes; };

        press (about.getCloseButton(), mouse);
        expect (closes == 1 && ! about.wasClosedByKeyboard(), "About: a Close click is a mouse close");
        press (about.getCloseButton(), keyboard);
        expect (closes == 2 && about.wasClosedByKeyboard(), "About: Return on Close (or an accessibility press) is a keyboard close");
        press (about.getCloseButton(), mouse);
        expect (about.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && closes == 4 && about.wasClosedByKeyboard(),
                "About: Escape is a keyboard close");
    }

    {
        ui::PromptPanel prompt;
        prompt.setBounds (0, 0, 1120, 720);
        auto closes = 0, confirms = 0;
        prompt.onClose = [&closes] { ++closes; };

        prompt.askToConfirm ("Delete preset", "Delete it?", "Delete", [&confirms] { ++confirms; });
        press (prompt.getCancelButton(), mouse);
        expect (closes == 1 && confirms == 0 && ! prompt.wasClosedByKeyboard(), "prompt: a Cancel click is a mouse close");

        prompt.askToConfirm ("Delete preset", "Delete it?", "Delete", [&confirms] { ++confirms; });
        press (prompt.getConfirmButton(), mouse);
        expect (closes == 2 && confirms == 1 && ! prompt.wasClosedByKeyboard(), "prompt: a Delete click is a mouse close");

        prompt.askToConfirm ("Delete preset", "Delete it?", "Delete", [&confirms] { ++confirms; });
        expect (prompt.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)) && closes == 3 && confirms == 2 && prompt.wasClosedByKeyboard(),
                "prompt: Return is a keyboard close");

        prompt.askToConfirm ("Delete preset", "Delete it?", "Delete", [&confirms] { ++confirms; });
        expect (prompt.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && closes == 4 && confirms == 2 && prompt.wasClosedByKeyboard(),
                "prompt: Escape is a keyboard close");

        prompt.askToConfirm ("Delete preset", "Delete it?", "Delete", [&confirms] { ++confirms; });
        press (prompt.getCancelButton(), keyboard);
        expect (closes == 5 && prompt.wasClosedByKeyboard(), "prompt: Return on Cancel is a keyboard close");
    }
}

/** Keys, the preset display, the soft keys and a selector's segments show the focus ring only for
    a focus from the keyboard (Tab), not for one a click gave; and only then is Return theirs. */
void testFocusRing()
{
    section ("focus ring: for Tab, not for a click; Return only with the ring");
    ui::IconKey key (ember::Icon::save, "Save preset");
    ui::PresetDisplay display;
    ui::SoftKey soft ("Auto Reset", ui::SoftKey::Mark::dot);
    const juce::KeyPress enter (juce::KeyPress::returnKey);

    for (auto* b : std::initializer_list<ui::FocusRingButton*> { &key, &display, &soft })
    {
        const juce::String name (b == &key ? "a key: " : b == &display ? "the preset display: " : "a soft key: ");
        b->focusGained (juce::Component::focusChangedByMouseClick);
        expect (! b->wasFocusedByKeyboard(), name + "a click gives no ring");
        expect (! b->keyPressed (enter), name + "after a click, Return is not the key's (it goes to the host)");
        b->focusGained (juce::Component::focusChangedByTabKey);
        expect (b->wasFocusedByKeyboard(), name + "Tab gives the ring");
        expect (b->keyPressed (enter), name + "with the ring, Return presses the key");
        b->focusLost (juce::Component::focusChangedDirectly);
        expect (! b->wasFocusedByKeyboard(), name + "the ring goes with the focus");
        expect (! b->keyPressed (enter), name + "without the focus, Return is not the key's");
        b->focusGained (juce::Component::focusChangedDirectly);
        expect (! b->wasFocusedByKeyboard(), name + "a direct grab (the view key after a switch by mouse) gives no ring");
        b->showFocusRing();
        expect (! b->wasFocusedByKeyboard(), name + "showFocusRing() without the focus shows nothing");
        b->focusLost (juce::Component::focusChangedDirectly);

        // The window loses the focus (ComponentPeer::handleFocusLoss: a "mouse click" loss with
        // no component focused) and gets it back (a direct gain): the ring comes back if it showed.
        b->focusGained (juce::Component::focusChangedByTabKey);
        b->focusLost (juce::Component::focusChangedByMouseClick);
        expect (! b->wasFocusedByKeyboard(), name + "the window loses the focus: the ring goes");
        b->focusGained (juce::Component::focusChangedDirectly);
        expect (b->wasFocusedByKeyboard() && b->keyPressed (enter), name + "the window gets it back: the ring and Return come back");
        b->focusLost (juce::Component::focusChangedByMouseClick);
        b->focusGained (juce::Component::focusChangedByMouseClick);
        expect (! b->wasFocusedByKeyboard(), name + "back by a click on the key itself: no ring");
        b->focusLost (juce::Component::focusChangedDirectly);
        b->focusGained (juce::Component::focusChangedDirectly);
        expect (! b->wasFocusedByKeyboard(), name + "a later direct grab: no ring");
        b->focusLost (juce::Component::focusChangedDirectly);

        b->focusGained (juce::Component::focusChangedByMouseClick);
        b->focusLost (juce::Component::focusChangedByMouseClick);
        b->focusGained (juce::Component::focusChangedDirectly);
        expect (! b->wasFocusedByKeyboard(), name + "clicked, then the window away and back: still no ring");
        b->focusLost (juce::Component::focusChangedDirectly);
    }
}

//==============================================================================
/** Sets an environment variable for the rest of a scope, and puts back what was there. */
struct ScopedVariable
{
    ScopedVariable (const char* nameIn, const char* value) : name (nameIn)
    {
        const auto* old = std::getenv (name);
        wasSet = old != nullptr;
        saved = wasSet ? old : "";
        set (value);
    }

    ~ScopedVariable()   { set (wasSet ? saved.c_str() : nullptr); }

    void set (const char* value) const
    {
       #if JUCE_WINDOWS
        _putenv_s (name, value != nullptr ? value : "");
       #else
        if (value != nullptr)
            setenv (name, value, 1);
        else
            unsetenv (name);
       #endif
    }

    const char* name;
    bool wasSet = false;
    std::string saved;
};

/** A tiny HTTP server on 127.0.0.1 for the real transport: one connection per request, answered
    as `answer` says. Records what it received. */
class LoopbackServer final : public juce::Thread
{
public:
    enum class Answer { json, redirect, silent };

    LoopbackServer() : juce::Thread ("loopback store")
    {
        listening = listener.createListener (0, "127.0.0.1");
        port = listener.getBoundPort();
        startThread();
    }

    ~LoopbackServer() override
    {
        release.signal();
        stopThread (5000);
    }

    juce::String base() const   { return "http://127.0.0.1:" + juce::String (port); }

    std::atomic<Answer> answer { Answer::json };
    juce::String replyBody { R"({"ok":true})" };
    juce::WaitableEvent release { true };   // ends a silent answer
    bool listening = false;
    int port = 0;

    juce::StringArray requests()
    {
        const std::scoped_lock lock (mutex);
        return received;
    }

    void run() override
    {
        while (! threadShouldExit())
        {
            if (listener.waitUntilReady (true, 20) != 1)
                continue;

            const std::unique_ptr<juce::StreamingSocket> client (listener.waitForNextConnection());

            if (client == nullptr)
                continue;

            const auto request = readRequest (*client);

            {
                const std::scoped_lock lock (mutex);
                received.add (request);
            }

            juce::String reply;

            switch (answer.load())
            {
                case Answer::json:
                    reply << "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                          << (int) replyBody.getNumBytesAsUTF8() << "\r\nConnection: close\r\n\r\n" << replyBody;
                    break;

                case Answer::redirect:
                    reply << "HTTP/1.1 302 Found\r\nLocation: " << base() << "/elsewhere\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                    break;

                case Answer::silent:
                    while (! threadShouldExit() && ! release.wait (20)) {}
                    break;
            }

            if (reply.isNotEmpty())
                client->write (reply.toRawUTF8(), (int) reply.getNumBytesAsUTF8());

            client->close();
        }
    }

private:
    /** The request line, the headers and the body, as received (up to 3 s). */
    static juce::String readRequest (juce::StreamingSocket& socket)
    {
        juce::MemoryBlock data;
        const auto end = juce::Time::getMillisecondCounter() + 3000;
        int bodyLength = -1, headerEnd = -1;

        while (juce::Time::getMillisecondCounter() < end)
        {
            if (headerEnd >= 0 && (int) data.getSize() >= headerEnd + bodyLength)
                break;

            if (socket.waitUntilReady (true, 20) != 1)
                continue;

            char buffer[2048];
            const auto n = socket.read (buffer, (int) sizeof (buffer), false);

            if (n <= 0)
                break;

            data.append (buffer, (size_t) n);
            const auto text = data.toString();

            if (headerEnd < 0 && text.contains ("\r\n\r\n"))
            {
                headerEnd = text.indexOf ("\r\n\r\n") + 4;
                bodyLength = 0;

                for (const auto& line : juce::StringArray::fromLines (text.substring (0, headerEnd)))
                    if (line.startsWithIgnoreCase ("Content-Length:"))
                        bodyLength = line.fromFirstOccurrenceOf (":", false, false).trim().getIntValue();
            }
        }

        return data.toString();
    }

    juce::StreamingSocket listener;
    std::mutex mutex;
    juce::StringArray received;
};

/** The real transport (curl on Linux, NSURLSession on macOS), on loopback only: what post() and
    get() send, a redirect not followed, cancel, and a silent server's time-out. */
void testHttpTransport()
{
    section ("HTTP transport (loopback)");

    // Never through a proxy: the server is on this machine.
    const ScopedVariable noProxy ("no_proxy", "127.0.0.1,localhost");
    const ScopedVariable noProxyUpper ("NO_PROXY", "127.0.0.1,localhost");

    LoopbackServer server;
    expect (server.listening && server.port > 0, "the loopback server listens");

    if (! server.listening)
        return;

    {
        const auto body = juce::String (R"({"key":"ABCDE-12345-FGHIJ-67890","machineId":"abc","productId":"prod_TestProduct01"})");
        server.replyBody = R"({"license":"x","signature":"y"})";
        const auto response = activation::createJuceHttpTransport()->post (server.base() + "/api/activate", body, 3000);
        const auto requests = server.requests();
        const auto request = requests.isEmpty() ? juce::String() : requests[requests.size() - 1];

        expect (response.reached && response.status == 200 && response.body == server.replyBody, "post(): the reply comes back");
        expect (request.startsWith ("POST /api/activate HTTP/1.1\r\n"), "post(): POST /api/activate");
        expect (request.endsWith ("\r\n\r\n" + body), "post(): the JSON body exactly");
        expect (request.containsIgnoreCase ("\r\nContent-Type: application/json\r\n") && request.containsIgnoreCase ("\r\nAccept: application/json\r\n"),
                "post(): JSON content type and Accept");
    }

    {
        server.replyBody = R"({"ok":true,"latestVersion":null})";
        const auto response = activation::createJuceHttpTransport()->get (server.base() + "/api/version?product=prod_TestProduct01", 3000);
        const auto requests = server.requests();
        const auto request = requests.isEmpty() ? juce::String() : requests[requests.size() - 1];
        const auto headers = request.upToFirstOccurrenceOf ("\r\n\r\n", false, false);
        const auto contentLength = headers.fromFirstOccurrenceOf ("Content-Length:", false, true).upToFirstOccurrenceOf ("\r\n", false, false).trim();

        expect (response.reached && response.status == 200 && response.body == server.replyBody, "get(): the reply comes back");
        expect (request.startsWith ("GET /api/version?product=prod_TestProduct01 HTTP/1.1\r\n"), "get(): GET /api/version?product=...");
        expect (request.endsWith ("\r\n\r\n") && (contentLength.isEmpty() || contentLength == "0"), "get(): no body");
        expect (headers.containsIgnoreCase ("\r\nAccept: application/json"), "get(): Accept: application/json");
        expect (headers.containsIgnoreCase ("\r\nUser-Agent: LufsMaxx") && ! headers.containsIgnoreCase ("User-Agent: curl"),
                "get(): User-Agent: LufsMaxx, not the platform's");
        expect (! headers.containsIgnoreCase ("\r\nCookie:") && ! headers.containsIgnoreCase ("\r\nAuthorization:"), "get(): no cookie, no authorization");
    }

    {
        server.answer = LoopbackServer::Answer::redirect;
        const auto before = server.requests().size();
        const auto response = activation::createJuceHttpTransport()->get (server.base() + "/api/version?product=x", 3000);
        juce::Thread::sleep (200);
        expect (response.reached && response.status == 302, "get(): a redirect comes back as its status (" + juce::String (response.status) + ")");
        expect (server.requests().size() == before + 1, "get(): the redirect is not followed");
    }

    {
        server.answer = LoopbackServer::Answer::silent;
        server.release.reset();
        auto transport = activation::createJuceHttpTransport();
        auto* raw = transport.get();
        juce::uint32 cancelledAt = 0;

        std::thread canceller ([raw, &cancelledAt]
        {
            juce::Thread::sleep (300);
            cancelledAt = juce::Time::getMillisecondCounter();
            raw->cancel();
        });

        const auto response = transport->get (server.base() + "/api/version?product=x", 10000);
        const auto returnedAt = juce::Time::getMillisecondCounter();
        canceller.join();
        server.release.signal();

        expect (! response.reached && returnedAt - cancelledAt < 1000, "get(): cancel() ends a waiting request ("
                                                                       + juce::String ((int) (returnedAt - cancelledAt)) + " ms)");

        const auto start = juce::Time::getMillisecondCounter();
        const auto later = transport->get (server.base() + "/api/version?product=x", 3000);
        expect (! later.reached && juce::Time::getMillisecondCounter() - start < 100, "get(): after cancel(), later calls fail at once");
    }

    {
        server.answer = LoopbackServer::Answer::silent;
        server.release.reset();
        const auto start = juce::Time::getMillisecondCounter();
        const auto response = activation::createJuceHttpTransport()->get (server.base() + "/api/version?product=x", 1000);
        const auto took = juce::Time::getMillisecondCounter() - start;
        server.release.signal();
        expect (! response.reached && took < 3500, "get(): a silent server times out (" + juce::String ((int) took) + " ms)");
    }
}

//==============================================================================
/** The shared checker with several editors, through the test seam: a fake store, a temporary
    user settings file, a fixed clock and a queue the test drains itself (this program has no
    message loop, so juce::MessageManager::callAsync would never deliver). */
struct UpdateEditorsFixture
{
    enum class Mode { answer, blockUntilReleased, blockUntilCancelled };

    struct Store
    {
        std::atomic<int> transports { 0 }, gets { 0 }, cancels { 0 };
        std::atomic<bool> getStarted { false };
        std::atomic<Mode> mode { Mode::answer };
        juce::WaitableEvent released { true };
    };

    class Transport final : public activation::HttpTransport
    {
    public:
        explicit Transport (Store& s) : store (s)   { ++store.transports; }

        activation::HttpResponse post (const juce::String&, const juce::String&, int) override   { return {}; }

        activation::HttpResponse get (const juce::String&, int) override
        {
            ++store.gets;
            store.getStarted = true;

            if (store.mode == Mode::blockUntilCancelled)
            {
                cancelledEvent.wait (20000);
                return {};
            }

            if (store.mode == Mode::blockUntilReleased)
                while (! cancelled && ! store.released.wait (5)) {}

            if (cancelled)
                return {};

            return { true, 200, R"({"ok":true,"product":"LufsMaxx","latestVersion":"0.10.2",)"
                                R"("downloadUrl":"https://downloads.example.invalid/LufsMaxx-0.10.2-Windows.exe",)"
                                R"("downloadUrlMac":"https://dl.example.invalid/LufsMaxx-0.10.2-macOS.pkg",)"
                                R"("notesUrl":"https://www.example.invalid/lufsmaxx","message":null})" };
        }

        void cancel() override
        {
            cancelled = true;
            ++store.cancels;
            cancelledEvent.signal();
        }

    private:
        Store& store;
        std::atomic<bool> cancelled { false };
        juce::WaitableEvent cancelledEvent { true };
    };

    explicit UpdateEditorsFixture (int startDelayMs = 1)
    {
        folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("lufsmaxx-update-editor-test", "");
        file = folder.getChildFile ("Anymeans").getChildFile ("LufsMaxx").getChildFile ("Settings.xml");

        update::Checker::Config config;
        config.url = update::versionUrl ("https://store.invalid", "prod_TestProduct01");
        config.currentVersion = "0.4.1";
        config.platform = update::Platform::other;
        config.settingsFile = file;
        config.makeTransport = [this] { return std::make_unique<Transport> (store); };
        config.now = [] { return (juce::int64) 1765000000000; };
        config.deliver = [this] (std::function<void()> f)
        {
            const std::scoped_lock lock (queueMutex);
            queue.push_back (std::move (f));
        };
        config.startDelayMs = startDelayMs;
        config.timeoutMs = 2000;
        update::setPluginConfigForTests (config);
    }

    ~UpdateEditorsFixture()
    {
        update::setPluginConfigForTests (std::nullopt);
        drain();
        folder.deleteRecursively();
    }

    /** Runs what the checker's threads delivered; how many there were. */
    int drain()
    {
        std::vector<std::function<void()>> now;

        {
            const std::scoped_lock lock (queueMutex);
            now.swap (queue);
        }

        for (auto& f : now)
            f();

        return (int) now.size();
    }

    /** As the message loop would: timers and deliveries, until `done` or the time is up. */
    bool pump (const std::function<bool()>& done, int timeoutMs = 5000)
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;

        while (! done())
        {
            if (juce::Time::getMillisecondCounter() > end)
                return false;

            juce::Thread::sleep (5);
            juce::Timer::callPendingTimersSynchronously();
            drain();
        }

        return true;
    }

    void fresh()
    {
        folder.deleteRecursively();
        store.gets = 0;
        store.transports = 0;
        store.cancels = 0;
        store.getStarted = false;
        store.mode = Mode::answer;
        store.released.reset();
    }

    juce::File folder, file;
    Store store;
    std::mutex queueMutex;
    std::vector<std::function<void()>> queue;
};

void testUpdateEditors()
{
    section ("update notice, several editors");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    UpdateEditorsFixture f;

    /** Processors as a host makes them, without the licence screen. */
    const auto makeProcessor = [] (View view)
    {
        auto p = std::make_unique<LufsMaxxProcessor>();
        p->licence.reset();
        p->setEditorLayout ({ view, Editor::sizeFor (view, 1.0) });
        return p;
    };

    const auto showing = [] (const std::unique_ptr<Editor>& e) { return e != nullptr && visibleNotices (*e).size() == 1; };
    const auto dismissedVersion = [&f]
    {
        const auto stored = update::Settings (f.file).read();
        return stored.has_value() ? stored->dismissedVersion : juce::String();
    };

    {
        auto pa = makeProcessor (View::full), pb = makeProcessor (View::compact);
        auto a = std::make_unique<Editor> (*pa);
        auto b = std::make_unique<Editor> (*pb);
        expect (f.pump ([&] { return showing (a) && showing (b); }), "two editors: the notice shows in both");
        expect (f.store.gets == 1, "two editors: one GET");
        expect (pa->updateChecker != nullptr && pb->updateChecker != nullptr && &pa->updateChecker->checker.get() == &pb->updateChecker->checker.get(),
                "both processors keep the one shared checker");

        auto* dismiss = findIn<ui::GlyphButton> (*visibleNotices (*a).front(), "Dismiss");
        expect (dismiss != nullptr && dismiss->onClick != nullptr, "the Dismiss key");

        if (dismiss != nullptr && dismiss->onClick != nullptr)
            dismiss->onClick();

        expect (visibleNotices (*a).empty() && visibleNotices (*b).empty(), "dismissed in one editor: gone from both at once");
        expect (f.pump ([&] { return dismissedVersion() == "0.10.2"; }), "the file holds the dismissed version (written off the message thread)");
    }

    {
        f.fresh();
        f.store.mode = UpdateEditorsFixture::Mode::blockUntilReleased;
        auto pa = makeProcessor (View::full), pb = makeProcessor (View::compact);
        auto a = std::make_unique<Editor> (*pa);
        auto b = std::make_unique<Editor> (*pb);
        expect (f.pump ([&] { return f.store.getStarted.load(); }), "the GET has started");

        a.reset();
        f.store.released.signal();
        expect (f.pump ([&] { return showing (b); }), "the first editor closed mid-run: the other still gets the notice");
        expect (f.store.gets == 1, "still one GET");
    }

    {
        // Closing every editor during a request waits for nothing: the processors keep the
        // checker, the request runs on and its reply is cached.
        f.fresh();
        f.store.mode = UpdateEditorsFixture::Mode::blockUntilReleased;
        auto pa = makeProcessor (View::full), pb = makeProcessor (View::compact);
        auto a = std::make_unique<Editor> (*pa);
        auto b = std::make_unique<Editor> (*pb);
        expect (f.pump ([&] { return f.store.getStarted.load(); }), "the GET has started");

        const auto start = juce::Time::getMillisecondCounter();
        a.reset();
        b.reset();
        const auto took = juce::Time::getMillisecondCounter() - start;
        auto* checker = pa->updateChecker != nullptr ? &pa->updateChecker->checker.get() : nullptr;

        expect (took < 500 && f.store.cancels == 0 && checker != nullptr && checker->isBusy(),
                "closing both editors during a request does not wait for it (" + juce::String ((int) took) + " ms); it runs on");

        f.store.released.signal();
        expect (checker != nullptr && f.pump ([&] { return ! checker->isBusy(); }), "the request ends in the background");
        const auto stored = update::Settings (f.file).read();
        expect (stored.has_value() && stored->checkedAt > 0 && stored->reply.latestVersion == "0.10.2", "the attempt is recorded, the reply cached");

        auto c = std::make_unique<Editor> (*pa);
        expect (showing (c), "the next editor shows the notice at once");
        expect (f.store.gets == 1, "with no new GET");
    }

    {
        // Unloading the plug-in (the last processor goes) during a request cancels it; the
        // attempt stays recorded, so the next load makes no request the same day.
        f.fresh();
        f.store.mode = UpdateEditorsFixture::Mode::blockUntilCancelled;

        {
            auto p = makeProcessor (View::full);
            auto a = std::make_unique<Editor> (*p);
            expect (f.pump ([&] { return f.store.getStarted.load(); }), "the GET has started");
            a.reset();

            const auto start = juce::Time::getMillisecondCounter();
            p.reset();
            const auto took = juce::Time::getMillisecondCounter() - start;

            expect (took < 2000, "unloading during a request does not hang (" + juce::String ((int) took) + " ms)");
            expect (f.store.cancels == 1, "the request was cancelled");
            f.drain();   // the run's last report finds no checker: dropped
        }

        const auto stored = update::Settings (f.file).read();
        expect (stored.has_value() && stored->checkedAt > 0, "the request went out: the attempt stays recorded");

        f.store.mode = UpdateEditorsFixture::Mode::answer;
        auto p = makeProcessor (View::compact);
        auto c = std::make_unique<Editor> (*p);
        auto* checker = p->updateChecker != nullptr ? &p->updateChecker->checker.get() : nullptr;
        expect (checker != nullptr && f.pump ([&] { return ! checker->isBusy(); }) && f.store.gets == 1,
                "the next load makes no request the same day");

        {
            update::EditorHook extra (*c, *p);
        }

        expect (c->onUpdateDownload == nullptr && c->onUpdateDismiss == nullptr, "a hook clears the editor's callbacks when it goes");
        c.reset();
    }
}

//==============================================================================
/** Processors as a host makes them, without the licence screen. */
std::unique_ptr<LufsMaxxProcessor> makeHostedProcessor (LufsMaxxProcessor::EditorView view)
{
    auto p = std::make_unique<LufsMaxxProcessor>();
    p->licence.reset();
    p->setEditorLayout ({ view, LufsMaxxEditor::sizeFor (view, 1.0) });
    return p;
}

/** The "Check for updates" switch in the About and settings panel, both views, with the shared
    checker on a fake store. */
void testUpdateSwitch()
{
    section ("update switch (About and settings)");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    UpdateEditorsFixture f;

    for (const auto view : { View::full, View::compact })
    {
        f.fresh();
        const auto compact = view == View::compact;
        const juce::String name (compact ? "compact: " : "full: ");

        auto pa = makeHostedProcessor (view), pb = makeHostedProcessor (view == View::full ? View::compact : View::full);
        auto a = std::make_unique<Editor> (*pa);
        auto b = std::make_unique<Editor> (*pb);
        expect (f.pump ([&] { return visibleNotices (*a).size() == 1 && visibleNotices (*b).size() == 1; }),
                name + "the notice shows in both editors");

        auto* panel = findIn<ui::AboutPanel> (*a);
        auto* sw = panel != nullptr ? &panel->getUpdateSwitch() : nullptr;
        expect (sw != nullptr && sw->isVisible() && sw->getToggleState() && a->getUpdateSwitch() == std::optional<bool> (true),
                name + "with a hook the row shows, on");

        if (panel == nullptr || sw == nullptr)
            continue;

        // The panel opens from the "About and settings" key: the hook reads the file again.
        auto opened = 0;
        const auto hookOpened = a->onAboutOpened;
        a->onAboutOpened = [&opened, hookOpened] { ++opened; if (hookOpened != nullptr) hookOpened(); };
        auto* aboutKey = findIn<ui::IconKey> (*a, "About and settings");
        expect (aboutKey != nullptr && aboutKey->getTooltip() == "About and settings\nProduct, version, licence and the update check.",
                name + "the About and settings key");

        if (aboutKey != nullptr && aboutKey->onClick != nullptr)
            aboutKey->onClick();

        expect (panel->isVisible() && opened == 1, name + "showing the panel calls onAboutOpened once");
        a->onAboutOpened = hookOpened;
        f.pump ([&] { return ! pa->updateChecker->checker->isBusy(); });

        // Geometry: inside the card, clear of the licence area and Close; room for the glow.
        a->setAboutExtra (std::make_unique<juce::Component>());
        const auto card = panel->getCardArea();
        const auto extra = panel->getExtraArea();
        const auto switchBox = sw->getBounds();
        auto* close = findIn<ui::FlatButton> (*panel, "Close");
        expect (card.getHeight() == (compact ? 232 : 364) && card.getWidth() == (compact ? 616 : 440), name + "the card with the row: " + card.toString());
        expect (card.contains (switchBox), name + "the switch " + switchBox.toString() + " lies inside the card");
        expect (extra.getWidth() == 392 && extra.getHeight() == 96 && ! extra.intersects (switchBox),
                name + "the switch clear of the licence area " + extra.toString());
        expect (close != nullptr && ! close->getBounds().intersects (switchBox), name + "the switch clear of Close");
        expect (sw->getWidth() == sw->getIdealWidth() && sw->getHeight() == 26, name + "the switch at its ideal size");
        expect ((float) sw->getIdealWidth() >= sw->getTrack().getRight() + 6.0f, name + "room right of the track for the ON glow");
        expect ((float) sw->getLabelBox().getWidth() >= ember::textWidth (sw->getLabelFont(), "Check for updates") + 0.5f,
                name + "the label box holds the label");
        expect (sw->getTooltip().startsWith ("Check for updates\n") && sw->getTooltip().contains ("Only the product ID and the name LufsMaxx are sent."),
                name + "the switch's hover help");

        const auto handler = static_cast<juce::Component&> (*sw).createAccessibilityHandler();
        expect (handler != nullptr && handler->getRole() == juce::AccessibilityRole::toggleButton && sw->getTitle() == "Check for updates",
                name + "a toggle button titled \"Check for updates\" for accessibility");

        // Off in one editor: the notice goes from both at once, the other switch follows.
        auto* otherPanel = findIn<ui::AboutPanel> (*b);
        sw->setToggleState (false, juce::sendNotificationSync);
        expect (visibleNotices (*a).empty() && visibleNotices (*b).empty() && ! a->getUpdateNotice().has_value() && ! b->getUpdateNotice().has_value(),
                name + "switched off: the notice goes from both editors at once");
        expect (otherPanel != nullptr && ! otherPanel->getUpdateSwitch().getToggleState() && b->getUpdateSwitch() == std::optional<bool> (false),
                name + "the other editor's switch is off too");

        auto& checker = pa->updateChecker->checker.get();
        expect (f.pump ([&] { return checker.isSwitchSaved() && ! checker.isWriting(); }), name + "the choice is written");
        const juce::PropertiesFile::Options options;
        expect (juce::PropertiesFile (f.file, options).getValue (update::Settings::key::updateCheck) == "0",
                name + "the user settings file says updateCheck=\"0\"");

        const auto getsBefore = f.store.gets.load();
        const auto transportsBefore = f.store.transports.load();
        f.store.gets = 0;
        auto pc = makeHostedProcessor (view);
        auto c = std::make_unique<Editor> (*pc);
        f.pump ([] { return false; }, 100);
        expect (f.store.gets == 0 && f.store.transports == transportsBefore && ! checker.isBusy(), name + "a third editor opens: no request");
        expect (getsBefore == 1, name + "one request in all");

        // Without a hook the row is hidden and the tall card is as before.
        c.reset();
        a->setUpdateSwitch (std::nullopt);
        expect (! sw->isVisible() && panel->getCardArea().getHeight() == (compact ? 232 : 344), name + "no hook: no row, the card as before");
        a->setUpdateSwitch (checker.isCheckOn());
        expect (sw->isVisible() && ! sw->getToggleState(), name + "shown again, off");
    }
}

/** The panel opens before the first check has read the user settings file (in the start delay):
    it reads the file at once, so the switch never shows the default over the user's choice. */
void testPanelInStartDelay()
{
    section ("update switch: the panel opens during the start delay");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    for (const auto view : { View::full, View::compact })
    {
        const juce::String name (view == View::compact ? "compact: " : "full: ");
        UpdateEditorsFixture f (400);
        expect (update::Settings (f.file).storeCheckOn (false), name + "the user settings file says off");

        auto pa = makeHostedProcessor (view);
        auto a = std::make_unique<Editor> (*pa);
        auto& checker = pa->updateChecker->checker.get();
        expect (checker.isBusy() && a->getUpdateSwitch() == std::optional<bool> (true),
                name + "before any read: the start delay runs and the switch shows the default (on)");

        auto* aboutKey = findIn<ui::IconKey> (*a, "About and settings");
        expect (aboutKey != nullptr && aboutKey->onClick != nullptr, name + "the About and settings key");

        if (aboutKey == nullptr || aboutKey->onClick == nullptr)
            continue;

        const auto start = juce::Time::getMillisecondCounter();
        aboutKey->onClick();
        const auto read = f.pump ([&] { return a->getUpdateSwitch() == std::optional<bool> (false); }, 2000);
        const auto took = juce::Time::getMillisecondCounter() - start;
        auto* panel = findIn<ui::AboutPanel> (*a);
        expect (read && took < 200, name + "the panel reads the file at once: off after " + juce::String (took) + " ms (the delay is 400)");
        expect (panel != nullptr && panel->isVisible() && ! panel->getUpdateSwitch().getToggleState(), name + "the panel's switch shows off");

        f.pump ([] { return false; }, 700);
        expect (f.store.gets == 0 && f.store.transports == 0 && ! checker.isBusy(), name + "off: no run follows, no request");
        a.reset();
        pa.reset();
    }
}

/** Keyboard focus in About and settings: Close first, and Tab only among the panel's keys. */
void testAboutFocus()
{
    section ("About and settings: keyboard focus and heading");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    LufsMaxxProcessor p;
    p.licence.reset();

    for (const auto view : { View::full, View::compact })
    {
        const juce::String name (view == View::compact ? "compact: " : "full: ");
        p.setEditorLayout ({ view, Editor::sizeFor (view, 1.0) });
        Editor editor (p);

        // No update check to switch (a development build): the gear key is just "About"; with
        // the switch it is "About and settings", and back again when the switch goes.
        const auto keyNamed = [&editor] (const juce::String& title, const juce::String& tooltip)
        {
            auto* key = findIn<ui::IconKey> (editor, title);
            return key != nullptr && key->getName() == title && key->getTooltip() == tooltip;
        };
        const juce::String aboutHelp ("About\nProduct, version and licence.");
        const juce::String settingsHelp ("About and settings\nProduct, version, licence and the update check.");
        expect (keyNamed ("About", aboutHelp) && findIn<ui::IconKey> (editor, "About and settings") == nullptr,
                name + "no switch: the key is \"About\"");
        editor.setUpdateSwitch (true);
        expect (keyNamed ("About and settings", settingsHelp), name + "with the switch: \"About and settings\"");
        editor.setUpdateSwitch (std::nullopt);
        expect (keyNamed ("About", aboutHelp), name + "the switch gone: \"About\" again");
        editor.setUpdateSwitch (true);

        // A stand-in licence section with its Deactivate key.
        auto extra = std::make_unique<juce::Component>();
        auto deactivate = std::make_unique<juce::TextButton> ("Deactivate");
        auto* deactivateKey = deactivate.get();
        extra->addAndMakeVisible (*deactivate);
        deactivate->setBounds (200, 30, 100, 26);
        juce::Component::SafePointer<juce::Component> keepAlive (extra.get());
        editor.setAboutExtra (std::move (extra));

        auto* aboutKey = findIn<ui::IconKey> (editor, "About and settings");

        if (aboutKey != nullptr && aboutKey->onClick != nullptr)
            aboutKey->onClick();

        auto* panel = findIn<ui::AboutPanel> (editor);
        expect (panel != nullptr && panel->isVisible(), name + "the panel shows");

        if (panel == nullptr)
            continue;

        auto& close = panel->getCloseButton();
        auto& sw = panel->getUpdateSwitch();
        const auto traverser = panel->createKeyboardFocusTraverser();
        const auto all = traverser->getAllComponents (panel);
        const auto has = [&all] (juce::Component* c) { return std::find (all.begin(), all.end(), c) != all.end(); };
        expect (all.size() == 3 && has (&close) && has (&sw) && has (deactivateKey),
                name + "Tab reaches Close, the switch and Deactivate (" + juce::String ((int) all.size()) + " keys)");

        // From Close forwards and backwards: never a component outside the panel (the header).
        auto outside = 0, steps = 0;

        for (const auto forwards : { true, false })
        {
            for (auto* c = (juce::Component*) &close; c != nullptr && steps < 20; ++steps)
            {
                c = forwards ? traverser->getNextComponent (c) : traverser->getPreviousComponent (c);

                if (c != nullptr && ! panel->isParentOf (c))
                    ++outside;
            }
        }

        expect (outside == 0, name + "Tab from Close never leaves the panel");
        // The order Tab follows (it wraps from the last back to the first).
        const auto nameOf = [&] (juce::Component* c) -> juce::String
        { return c == &close ? "Close" : c == &sw ? "switch" : c == deactivateKey ? "Deactivate" : "other"; };
        juce::StringArray order;

        for (auto* c : all)
            order.add (nameOf (c));

        expect (order.joinIntoString (", ") == "Close, switch, Deactivate",
                name + "Tab goes Close, the switch, Deactivate (" + order.joinIntoString (", ") + ")");
        expect (close.getWantsKeyboardFocus() && panel->isKeyboardFocusContainer(), name + "Close takes the focus; the panel keeps Tab inside");
        expect (! close.getMouseClickGrabsKeyboardFocus() && ! sw.getMouseClickGrabsKeyboardFocus(),
                name + "a click does not take the focus (the focus ring follows the keyboard only)");

        // The heading in the card's 32-unit top margin, above the logo row and Close, 10 units
        // down: not pressed against the card's top edge.
        const auto card = panel->getCardArea();
        const auto heading = panel->getHeadingArea();
        expect (card.contains (heading) && heading.getY() == card.getY() + 10 && heading.getBottom() <= card.getY() + 32
                    && heading.getBottom() < close.getY() && close.getY() == card.getY() + 32 && heading.getX() == card.getX() + 24,
                name + "the heading " + heading.toString() + " sits in the card's top margin, above Close " + close.getBounds().toString());

        // Space flips the focused switch, as Return does; each press tells onUpdateSwitch once.
        auto flips = 0;
        const auto before = sw.getToggleState();
        panel->onUpdateSwitch = [&flips] (bool) { ++flips; };
        const auto spaceUsed = sw.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        expect (spaceUsed && flips == 1 && sw.getToggleState() != before, name + "Space flips the switch once");
        // A held Space: JUCE passes its repeats to keyPressed with no key-up between them.
        for (int i = 0; i < 5; ++i)
            expect (sw.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)), name + "a repeat of a held Space is the switch's");

        expect (flips == 1 && sw.getToggleState() != before, name + "Space held: the repeats flip nothing (one flip per press)");
        sw.focusLost (juce::Component::focusChangedDirectly);   // the press ends (here: the focus goes; a key-up does the same)
        expect (sw.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)) && flips == 2 && sw.getToggleState() == before,
                name + "the next press flips it back");
        sw.focusLost (juce::Component::focusChangedDirectly);
        expect (! sw.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey, juce::ModifierKeys::commandModifier, 0)) && flips == 2,
                name + "Cmd+Space is not the switch's (it goes on to the host) and flips nothing");
    }
}

/** No update request while an overlay (the licence key screen) covers the only editor. */
void testUpdateUnderOverlay()
{
    section ("update check under an overlay");
    using View = LufsMaxxProcessor::EditorView;
    using Editor = LufsMaxxEditor;

    UpdateEditorsFixture f;
    auto pa = makeHostedProcessor (View::full);
    auto a = std::make_unique<Editor> (*pa);
    a->setOverlay (std::make_unique<juce::Component>());   // before any timer runs: the 1 ms start delay has not fired
    f.pump ([] { return false; }, 50);
    auto& checker = pa->updateChecker->checker.get();
    expect (f.store.transports == 0 && f.store.gets == 0 && checker.getOpenEditors() == 0, "an overlay over the only editor: no transport, no request");

    a->setOverlay (nullptr);
    expect (f.pump ([&] { return f.store.gets == 1 && ! checker.isBusy(); }), "the overlay goes: the check runs (1 request)");

    a->setOverlay (std::make_unique<juce::Component>());
    a->setOverlay (nullptr);
    f.pump ([&] { return ! checker.isBusy(); });
    f.pump ([] { return false; }, 30);
    expect (f.store.gets == 1, "up and down again: still 1 request (once a day)");

    auto pb = makeHostedProcessor (View::compact);
    auto b = std::make_unique<Editor> (*pb);
    expect (checker.getOpenEditors() == 2, "two editors open");
    a->setOverlay (std::make_unique<juce::Component>());
    expect (checker.getOpenEditors() == 1, "an overlay over the first: one counts");
    a.reset();
    expect (checker.getOpenEditors() == 1, "closing the first under its overlay leaves the second counted");
    b.reset();
    expect (checker.getOpenEditors() == 0, "and none once both are closed");
    f.pump ([&] { return ! checker.isBusy(); });
}

/** One store address for everything, and the business name. */
void testStoreUrl()
{
    section ("store address and company");

   #if LUFSMAXX_ACTIVATION
    expect (juce::String (activation::storeUrl) == LUFSMAXX_STORE_URL, "activation uses LUFSMAXX_STORE_URL");
   #endif

   #if LUFSMAXX_UPDATE_CHECK
    expect (update::pluginConfig().url == update::versionUrl (LUFSMAXX_STORE_URL, LUFSMAXX_PRODUCT_ID),
            "the update check asks LUFSMAXX_STORE_URL: " + update::pluginConfig().url);
   #endif

    // Only a build for the local mock store has an http:// address.
    if (! juce::String (LUFSMAXX_STORE_URL).startsWith ("http://"))
        expect (juce::String (LUFSMAXX_STORE_URL) == "https://store.anymeansaudio.com", "the store is " + juce::String (LUFSMAXX_STORE_URL));

    expect (juce::String (JucePlugin_Manufacturer) == "AnyMeans Audio", "the company name is " + juce::String (JucePlugin_Manufacturer));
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
    update::allowChecksInThisProcess (false);   // no test ever asks the real store
    const juce::ScopedJuceInitialiser_GUI juceInit;

    testDefaults();
    testDescriptions();
    testFactoryPresets();
    testUserPresets();
    testState();
    testEditorView();
    testEditor();
    testUpdateNotice();
    testNoticeHit();
    testClickFocus();
    testPanelCloseFocus();
    testFocusRing();
    testHttpTransport();
    testUpdateEditors();
    testUpdateSwitch();
    testPanelInStartDelay();
    testAboutFocus();
    testUpdateUnderOverlay();
    testStoreUrl();
    testMeterBridge();
    testAutoReset();

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
