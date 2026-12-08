// Tests for the plug-in's plumbing around the engine: parameter defaults, descriptions, factory
// and user presets, the saved state (auto reset, preset name, older states, the editor's view),
// the editor's keys and views, and the meter bridge (spectrum taps, reduction peaks, automatic
// loudness reset). Runs against the real processor.

#include <cmath>
#include <iostream>
#include <map>
#include <set>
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
    testEditorView();
    testEditor();
    testMeterBridge();
    testAutoReset();

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
