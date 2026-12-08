#pragma once

#include <atomic>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

namespace presets
{

/** One preset as the editor lists it. */
struct Preset
{
    juce::String name;          ///< empty: "no preset" (an older session, or the preset was deleted)
    juce::String category;      ///< factory: "Start", "Transparent", "Loud", "Character", "Delivery"; user: "User"
    juce::String description;   ///< one line
    bool isFactory = false;
    int factoryIndex = -1;      ///< factory presets: index, which is also the host program number
    juce::File file;            ///< user presets: the file

    bool isValid() const noexcept   { return name.isNotEmpty(); }
    bool isUser() const noexcept    { return isValid() && ! isFactory; }
};

/** Factory presets (embedded, read-only, also the host's program list) and user presets (files).

    Preset format: XML, root <LufsMaxxPreset formatVersion="1" name category description> with
    one <PARAM id value/> child per parameter, values in the parameter's own units, as in the
    plug-in state. Loading is tolerant: a parameter that is missing takes its default, an unknown
    one is ignored, a value out of range is brought into range.

    Bypass, Delta and Gain Match (`link`) are monitoring switches, not part of a sound: presets
    neither store nor change them, and changing them does not mark a preset as modified.

    User presets live in userFolder() (defaultUserFolder() unless set), one
    "<name>.lmxpreset" file each:
      macOS    ~/Library/Application Support/Anymeans/LufsMaxx/Presets
      Windows  %APPDATA%\Anymeans\LufsMaxx\Presets
      Linux    ~/.config/Anymeans/LufsMaxx/Presets

    Threads: everything here is for the message thread, except that the processor also calls
    writeState() / readState() / loadFactory() from whatever thread the host uses for state and
    program changes. Internally locked; never call from the audio thread (it reads files and
    allocates).

    Change notification: a ChangeBroadcaster. It sends a change message (asynchronously) when the
    current preset, its name or the user preset list changes. isModified() is NOT broadcast:
    poll it from the editor's timer (it costs a few comparisons).
*/
class PresetManager final : public juce::ChangeBroadcaster
{
public:
    /** `processor` must already own all its parameters. */
    explicit PresetManager (juce::AudioProcessor& processor);
    ~PresetManager() override;

    static constexpr const char* fileExtension = ".lmxpreset";
    static constexpr const char* userCategory  = "User";

    /** <app data>/Anymeans/LufsMaxx/Presets (see the class comment). It may not exist yet. */
    static juce::File defaultUserFolder();

    juce::File userFolder() const;
    void setUserFolder (const juce::File& folder);   ///< for tests or a settings page; rescans

    /** True for parameters a preset stores (all but bypass, delta and link). */
    static bool isStoredInPresets (const juce::String& parameterId);

    //==============================================================================
    // Lists

    int numFactoryPresets() const noexcept;
    Preset factoryPreset (int index) const;                ///< invalid Preset for a bad index
    std::vector<Preset> factoryPresets() const;

    /** User presets sorted by name. Scans the folder on first use; refreshUserPresets() rescans
        (call it when a menu opens, so presets added outside the plug-in show up). */
    std::vector<Preset> userPresets();
    void refreshUserPresets();

    /** Factory presets in order, then user presets by name: the order next / previous follow. */
    std::vector<Preset> allPresets();

    //==============================================================================
    // Current preset

    Preset currentPreset() const;
    juce::String currentName() const;                      ///< empty when there is none

    /** True while a preset is current and any stored parameter differs from it. */
    bool isModified() const;

    /** The host program number: the factory preset loaded last (0 = Init until another is chosen). */
    int programIndex() const noexcept;

    //==============================================================================
    // Loading. Each returns false (and changes nothing) if the preset cannot be read.

    bool loadFactory (int index);
    bool loadUser (const juce::File& file);
    bool load (const Preset& preset);
    bool loadNext();                                        ///< wraps around
    bool loadPrevious();                                    ///< wraps around
    bool reloadCurrent();                                   ///< discards changes

    //==============================================================================
    // Saving. A failed Result carries a short message for the user.

    /** True if save() can overwrite the current preset (it is a user preset). */
    bool canSave() const;

    /** Overwrites the current user preset with the current settings. */
    juce::Result save();

    /** Saves the current settings as a new user preset and makes it current. Fails if a user
        preset of that name exists, unless `overwrite`. */
    juce::Result saveAs (const juce::String& name, const juce::String& description = {}, bool overwrite = false);

    /** Renames the current user preset (its saved settings stay as they were). */
    juce::Result renameCurrent (const juce::String& newName);

    /** Moves the current user preset's file to the trash. The settings stay; no preset is current. */
    juce::Result deleteCurrent();

    /** Moves any user preset's file to the trash. */
    juce::Result deleteUserPreset (const juce::File& file);

    /** Off: delete files outright instead of moving them to the trash (tests). On by default. */
    void setDeleteToTrash (bool shouldUseTrash) noexcept    { deleteToTrash = shouldUseTrash; }

    /** True if a user preset file of that name exists (for "replace?" questions). */
    bool userPresetExists (const juce::String& name) const;

    /** The file a user preset of that name is saved in. */
    juce::File fileForName (const juce::String& name) const;

    /** Opens the user preset folder in the file browser (creating it if needed). */
    void revealUserFolder();

    //==============================================================================
    // Plug-in state (called by the processor)

    /** Adds presetName, presetKind ("factory" / "user") and programIndex to the state root. */
    void writeState (juce::ValueTree& state) const;

    /** Reads them back after the parameters were restored. Missing (older sessions): no preset
        is current. A user preset whose file is gone stays current by name, unmodified. */
    void readState (const juce::ValueTree& state);

private:
    struct Value
    {
        juce::String id;
        float value = 0.0f;
    };

    struct Definition
    {
        Preset info;
        std::vector<Value> values;
    };

    static bool parse (const juce::XmlElement& xml, Definition& result);
    static bool readFile (const juce::File& file, Definition& result);
    std::unique_ptr<juce::XmlElement> createXml (const Preset& info) const;
    juce::Result writeFile (const juce::File& file, const Preset& info) const;

    std::vector<float> targetValues (const Definition&) const;   ///< normalised, per stored parameter
    std::vector<float> currentValues() const;
    void apply (const std::vector<float>& normalised);
    bool loadDefinition (const Definition&);

    void scanUserFolderLocked();
    const Definition* factoryByName (const juce::String& name) const;
    int indexInAll (const std::vector<Preset>& all) const;

    juce::AudioProcessor& processor;
    std::vector<juce::RangedAudioParameter*> stored;   // the parameters presets store, in declared order
    std::vector<Definition> factory;

    mutable juce::CriticalSection lock;
    juce::File folder;
    std::vector<Preset> userList;
    bool userListValid = false;

    Preset current;
    std::vector<float> reference;                       // normalised values of the current preset
    std::atomic<int> program { 0 };
    std::atomic<bool> deleteToTrash { true };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PresetManager)
};

} // namespace presets
