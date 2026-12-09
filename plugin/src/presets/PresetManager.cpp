#include "PresetManager.h"

#include <algorithm>
#include <cmath>

#include "LufsMaxxPresets.h"
#include "Parameters.h"

namespace presets
{

namespace
{
    namespace key
    {
        constexpr const char* root           = "LufsMaxxPreset";
        constexpr const char* formatVersion  = "formatVersion";
        constexpr const char* name           = "name";
        constexpr const char* category       = "category";
        constexpr const char* description    = "description";
        constexpr const char* parameter      = "PARAM";
        constexpr const char* parameterId    = "id";
        constexpr const char* parameterValue = "value";

        // Plug-in state attributes.
        constexpr const char* presetName     = "presetName";
        constexpr const char* presetKind     = "presetKind";
        constexpr const char* programIndex   = "programIndex";
        constexpr const char* kindFactory    = "factory";
        constexpr const char* kindUser       = "user";
    }

    constexpr int presetFormatVersion = 1;

    /** Normalised values closer than this count as equal (a step of the finest parameter, Gain,
        is 0.0005). */
    constexpr float sameValue = 1.0e-4f;

    /** Reads a number written as text; anything that is not a plain finite number fails. */
    bool readNumber (const juce::String& text, float& result)
    {
        const auto trimmed = text.trim();

        if (trimmed.isEmpty() || ! trimmed.containsOnly ("0123456789.eE+-"))
            return false;

        const auto value = trimmed.getFloatValue();

        if (! std::isfinite (value))
            return false;

        result = value;
        return true;
    }

    juce::String cleanName (const juce::String& name)
    {
        return name.trim().removeCharacters ("\r\n\t").substring (0, 64).trim();
    }

    bool sameFile (const juce::File& a, const juce::File& b)
    {
        return a.getFullPathName().equalsIgnoreCase (b.getFullPathName());
    }
}

//==============================================================================
PresetManager::PresetManager (juce::AudioProcessor& p)
    : processor (p), folder (defaultUserFolder())
{
    for (auto* parameter : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
            if (isStoredInPresets (ranged->getParameterID()))
                stored.push_back (ranged);

    // Factory presets, in file name order ("01-init.xml", "02-...").
    std::vector<std::pair<juce::String, const char*>> resources;

    for (int i = 0; i < LufsMaxxPresets::namedResourceListSize; ++i)
    {
        const auto* resourceName = LufsMaxxPresets::namedResourceList[i];
        resources.emplace_back (juce::String (LufsMaxxPresets::getNamedResourceOriginalFilename (resourceName)), resourceName);
    }

    std::sort (resources.begin(), resources.end(),
               [] (const auto& a, const auto& b) { return a.first.compareNatural (b.first) < 0; });

    for (const auto& [fileName, resourceName] : resources)
    {
        int size = 0;
        const auto* data = LufsMaxxPresets::getNamedResource (resourceName, size);

        if (data == nullptr || size <= 0)
            continue;

        const auto xml = juce::parseXML (juce::String::fromUTF8 (data, size));
        Definition definition;

        if (xml != nullptr && parse (*xml, definition))
        {
            definition.info.isFactory = true;
            definition.info.factoryIndex = (int) factory.size();
            factory.push_back (std::move (definition));
        }
        else
        {
            jassertfalse;   // a broken factory preset file
        }
    }

    // A new instance stands on Init (whose values are the parameter defaults).
    if (! factory.empty())
    {
        current = factory.front().info;
        reference = targetValues (factory.front());
    }
}

PresetManager::~PresetManager() = default;

juce::File PresetManager::defaultUserFolder()
{
    auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);

   #if JUCE_MAC
    base = base.getChildFile ("Application Support");
   #endif

    return base.getChildFile ("Anymeans").getChildFile ("LufsMaxx").getChildFile ("Presets");
}

juce::File PresetManager::userFolder() const
{
    const juce::ScopedLock sl (lock);
    return folder;
}

void PresetManager::setUserFolder (const juce::File& newFolder)
{
    {
        const juce::ScopedLock sl (lock);
        folder = newFolder;
        userListValid = false;
    }

    sendChangeMessage();
}

bool PresetManager::isStoredInPresets (const juce::String& parameterId)
{
    return parameterId != params::id::bypass
        && parameterId != params::id::delta
        && parameterId != params::id::link;
}

//==============================================================================
bool PresetManager::parse (const juce::XmlElement& xml, Definition& result)
{
    if (! xml.hasTagName (key::root))
        return false;

    Definition definition;
    definition.info.name = cleanName (xml.getStringAttribute (key::name));
    definition.info.category = xml.getStringAttribute (key::category).trim();
    definition.info.description = xml.getStringAttribute (key::description).trim();

    for (const auto* child : xml.getChildWithTagNameIterator (key::parameter))
    {
        const auto id = child->getStringAttribute (key::parameterId);

        if (float value = 0.0f; id.isNotEmpty() && readNumber (child->getStringAttribute (key::parameterValue), value))
            definition.values.push_back ({ id, value });
    }

    result = std::move (definition);
    return true;
}

bool PresetManager::readFile (const juce::File& file, Definition& result)
{
    if (! file.existsAsFile() || file.getSize() > 1024 * 1024)
        return false;

    const auto xml = juce::parseXML (file);

    if (xml == nullptr || ! parse (*xml, result))
        return false;

    if (result.info.name.isEmpty())
        result.info.name = file.getFileNameWithoutExtension();

    if (result.info.category.isEmpty())
        result.info.category = userCategory;

    result.info.isFactory = false;
    result.info.factoryIndex = -1;
    result.info.file = file;
    return true;
}

std::unique_ptr<juce::XmlElement> PresetManager::createXml (const Preset& info) const
{
    auto xml = std::make_unique<juce::XmlElement> (key::root);
    xml->setAttribute (key::formatVersion, presetFormatVersion);
    xml->setAttribute (key::name, info.name);
    xml->setAttribute (key::category, info.category.isNotEmpty() ? info.category : juce::String (userCategory));
    xml->setAttribute (key::description, info.description);

    for (auto* parameter : stored)
    {
        const auto value = parameter->convertFrom0to1 (parameter->getValue());

        auto* child = xml->createNewChildElement (key::parameter);
        child->setAttribute (key::parameterId, parameter->getParameterID());
        child->setAttribute (key::parameterValue, juce::String (value, 4).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."));
    }

    return xml;
}

juce::Result PresetManager::writeFile (const juce::File& file, const Preset& info) const
{
    if (const auto created = file.getParentDirectory().createDirectory(); created.failed())
        return juce::Result::fail ("Could not create the preset folder: " + created.getErrorMessage());

    const auto xml = createXml (info);

    if (xml == nullptr || ! xml->writeTo (file))
        return juce::Result::fail ("Could not write the preset file " + file.getFullPathName());

    return juce::Result::ok();
}

//==============================================================================
std::vector<float> PresetManager::targetValues (const Definition& definition) const
{
    std::vector<float> result;
    result.reserve (stored.size());

    for (auto* parameter : stored)
    {
        const auto& range = parameter->getNormalisableRange();
        float value = parameter->convertFrom0to1 (parameter->getDefaultValue());

        for (const auto& entry : definition.values)
        {
            if (entry.id == parameter->getParameterID())
            {
                value = range.snapToLegalValue (juce::jlimit (range.start, range.end, entry.value));
                break;
            }
        }

        result.push_back (parameter->convertTo0to1 (value));
    }

    return result;
}

std::vector<float> PresetManager::currentValues() const
{
    std::vector<float> result;
    result.reserve (stored.size());

    for (auto* parameter : stored)
        result.push_back (parameter->getValue());

    return result;
}

void PresetManager::apply (const std::vector<float>& normalised)
{
    jassert (normalised.size() == stored.size());

    for (size_t i = 0; i < stored.size() && i < normalised.size(); ++i)
    {
        auto* parameter = stored[i];

        if (std::abs (parameter->getValue() - normalised[i]) < sameValue * 0.01f)
            continue;

        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost (normalised[i]);
        parameter->endChangeGesture();
    }
}

bool PresetManager::loadDefinition (const Definition& definition)
{
    const auto target = targetValues (definition);

    // Parameters change outside the lock: hosts react to them synchronously.
    apply (target);

    {
        const juce::ScopedLock sl (lock);
        current = definition.info;
        reference = currentValues();   // exactly what the parameters hold now

        if (definition.info.isFactory)
            program.store (definition.info.factoryIndex);
    }

    sendChangeMessage();
    return true;
}

//==============================================================================
int PresetManager::numFactoryPresets() const noexcept
{
    return (int) factory.size();
}

Preset PresetManager::factoryPreset (int index) const
{
    return juce::isPositiveAndBelow (index, (int) factory.size()) ? factory[(size_t) index].info : Preset();
}

std::vector<Preset> PresetManager::factoryPresets() const
{
    std::vector<Preset> result;

    for (const auto& definition : factory)
        result.push_back (definition.info);

    return result;
}

void PresetManager::scanUserFolderLocked()
{
    userList.clear();
    userListValid = true;

    if (! folder.isDirectory())
        return;

    for (const auto& entry : juce::RangedDirectoryIterator (folder, false, juce::String ("*") + fileExtension,
                                                            juce::File::findFiles))
    {
        Definition definition;

        if (readFile (entry.getFile(), definition))
            userList.push_back (definition.info);
    }

    std::sort (userList.begin(), userList.end(),
               [] (const Preset& a, const Preset& b) { return a.name.compareNatural (b.name) < 0; });
}

std::vector<Preset> PresetManager::userPresets()
{
    const juce::ScopedLock sl (lock);

    if (! userListValid)
        scanUserFolderLocked();

    return userList;
}

void PresetManager::refreshUserPresets()
{
    {
        const juce::ScopedLock sl (lock);
        scanUserFolderLocked();
    }

    sendChangeMessage();
}

std::vector<Preset> PresetManager::allPresets()
{
    auto result = factoryPresets();
    const auto user = userPresets();
    result.insert (result.end(), user.begin(), user.end());
    return result;
}

//==============================================================================
Preset PresetManager::currentPreset() const
{
    const juce::ScopedLock sl (lock);
    return current;
}

juce::String PresetManager::currentName() const
{
    const juce::ScopedLock sl (lock);
    return current.name;
}

bool PresetManager::isModified() const
{
    const juce::ScopedLock sl (lock);

    if (! current.isValid() || reference.size() != stored.size())
        return false;

    for (size_t i = 0; i < stored.size(); ++i)
        if (std::abs (stored[i]->getValue() - reference[i]) > sameValue)
            return true;

    return false;
}

int PresetManager::programIndex() const noexcept
{
    return program.load();
}

//==============================================================================
bool PresetManager::loadFactory (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) factory.size()))
        return false;

    return loadDefinition (factory[(size_t) index]);
}

bool PresetManager::loadUser (const juce::File& file)
{
    Definition definition;

    if (! readFile (file, definition))
        return false;

    return loadDefinition (definition);
}

bool PresetManager::load (const Preset& preset)
{
    if (preset.isFactory)
        return loadFactory (preset.factoryIndex);

    return preset.isValid() && loadUser (preset.file);
}

int PresetManager::indexInAll (const std::vector<Preset>& all) const
{
    const auto now = currentPreset();

    for (size_t i = 0; i < all.size(); ++i)
    {
        const auto& candidate = all[i];

        if (now.isFactory ? (candidate.isFactory && candidate.factoryIndex == now.factoryIndex)
                          : (! candidate.isFactory && now.isValid() && sameFile (candidate.file, now.file)))
            return (int) i;
    }

    return -1;
}

bool PresetManager::loadNext()
{
    const auto all = allPresets();

    if (all.empty())
        return false;

    const int index = indexInAll (all);
    return load (all[(size_t) ((index + 1) % (int) all.size())]);
}

bool PresetManager::loadPrevious()
{
    const auto all = allPresets();

    if (all.empty())
        return false;

    const int index = indexInAll (all);
    const int count = (int) all.size();
    return load (all[(size_t) (index < 0 ? count - 1 : (index + count - 1) % count)]);
}

bool PresetManager::reloadCurrent()
{
    return load (currentPreset());
}

//==============================================================================
bool PresetManager::canSave() const
{
    const juce::ScopedLock sl (lock);
    return current.isUser();
}

juce::File PresetManager::fileForName (const juce::String& name) const
{
    const auto legal = juce::File::createLegalFileName (cleanName (name));
    return userFolder().getChildFile (legal + fileExtension);
}

bool PresetManager::userPresetExists (const juce::String& name) const
{
    return cleanName (name).isNotEmpty() && fileForName (name).existsAsFile();
}

juce::Result PresetManager::save()
{
    Preset target;

    {
        const juce::ScopedLock sl (lock);

        if (! current.isUser())
            return juce::Result::fail ("Factory presets can't be overwritten. Use Save As to keep your settings.");

        target = current;

        if (target.file == juce::File())
            target.file = fileForName (target.name);
    }

    if (const auto result = writeFile (target.file, target); result.failed())
        return result;

    {
        const juce::ScopedLock sl (lock);
        current = target;
        reference = currentValues();
        userListValid = false;
    }

    sendChangeMessage();
    return juce::Result::ok();
}

juce::Result PresetManager::saveAs (const juce::String& name, const juce::String& description, bool overwrite)
{
    const auto cleaned = cleanName (name);

    if (cleaned.isEmpty() || juce::File::createLegalFileName (cleaned).isEmpty())
        return juce::Result::fail ("Please enter a name for the preset.");

    const auto file = fileForName (cleaned);

    if (file.existsAsFile() && ! overwrite)
        return juce::Result::fail ("A preset called \"" + cleaned + "\" already exists.");

    Preset info;
    info.name = cleaned;
    info.category = userCategory;
    info.description = description.trim().removeCharacters ("\r\n");
    info.file = file;

    if (const auto result = writeFile (file, info); result.failed())
        return result;

    {
        const juce::ScopedLock sl (lock);
        current = info;
        reference = currentValues();
        scanUserFolderLocked();
    }

    sendChangeMessage();
    return juce::Result::ok();
}

juce::Result PresetManager::renameCurrent (const juce::String& newName)
{
    const auto now = currentPreset();

    if (! now.isUser())
        return juce::Result::fail ("Only your own presets can be renamed.");

    const auto cleaned = cleanName (newName);

    if (cleaned.isEmpty() || juce::File::createLegalFileName (cleaned).isEmpty())
        return juce::Result::fail ("Please enter a name for the preset.");

    const auto oldFile = now.file != juce::File() ? now.file : fileForName (now.name);
    const auto newFile = fileForName (cleaned);
    const bool sameTarget = sameFile (oldFile, newFile);

    if (! sameTarget && newFile.existsAsFile())
        return juce::Result::fail ("A preset called \"" + cleaned + "\" already exists.");

    // Keep the preset's saved settings: rewrite its own file under the new name.
    auto xml = oldFile.existsAsFile() ? juce::parseXML (oldFile) : nullptr;

    if (xml == nullptr || ! xml->hasTagName (key::root))
        xml = createXml (now);   // the file is gone: save the current settings instead

    xml->setAttribute (key::name, cleaned);

    if (const auto created = newFile.getParentDirectory().createDirectory(); created.failed())
        return juce::Result::fail ("Could not create the preset folder: " + created.getErrorMessage());

    if (sameTarget)
    {
        // Only the spelling changed (case-insensitive file systems): write in place, then rename.
        if (! xml->writeTo (oldFile))
            return juce::Result::fail ("Could not write the preset file " + oldFile.getFullPathName());

        if (oldFile.getFileName() != newFile.getFileName())
            oldFile.moveFileTo (newFile);
    }
    else
    {
        if (! xml->writeTo (newFile))
            return juce::Result::fail ("Could not write the preset file " + newFile.getFullPathName());

        oldFile.deleteFile();
    }

    {
        const juce::ScopedLock sl (lock);
        current.name = cleaned;
        current.file = newFile;
        scanUserFolderLocked();
    }

    sendChangeMessage();
    return juce::Result::ok();
}

juce::Result PresetManager::deleteUserPreset (const juce::File& file)
{
    if (! file.existsAsFile())
        return juce::Result::fail ("The preset file no longer exists.");

    if (! (deleteToTrash.load() && file.moveToTrash()) && ! file.deleteFile())
        return juce::Result::fail ("Could not delete " + file.getFullPathName());

    {
        const juce::ScopedLock sl (lock);

        if (current.isUser() && sameFile (current.file, file))
        {
            current = {};
            reference.clear();
        }

        scanUserFolderLocked();
    }

    sendChangeMessage();
    return juce::Result::ok();
}

juce::Result PresetManager::deleteCurrent()
{
    const auto now = currentPreset();

    if (! now.isUser())
        return juce::Result::fail ("Only your own presets can be deleted.");

    return deleteUserPreset (now.file != juce::File() ? now.file : fileForName (now.name));
}

void PresetManager::revealUserFolder()
{
    const auto dir = userFolder();
    dir.createDirectory();
    dir.startAsProcess();
}

//==============================================================================
void PresetManager::writeState (juce::ValueTree& state) const
{
    const juce::ScopedLock sl (lock);

    if (current.isValid())
    {
        state.setProperty (key::presetName, current.name, nullptr);
        state.setProperty (key::presetKind, current.isFactory ? key::kindFactory : key::kindUser, nullptr);
    }

    state.setProperty (key::programIndex, program.load(), nullptr);
}

void PresetManager::readState (const juce::ValueTree& state)
{
    const auto name = cleanName (state.getProperty (key::presetName).toString());
    const auto kind = state.getProperty (key::presetKind).toString();
    const int savedProgram = state.getProperty (key::programIndex, 0);

    Preset restored;
    std::vector<float> restoredReference;

    if (name.isNotEmpty() && kind == key::kindFactory)
    {
        if (const auto* definition = factoryByName (name))
        {
            restored = definition->info;
            restoredReference = targetValues (*definition);
        }
    }
    else if (name.isNotEmpty() && kind == key::kindUser)
    {
        Definition definition;

        if (readFile (fileForName (name), definition))
        {
            restored = definition.info;
            restoredReference = targetValues (definition);
        }
        else
        {
            // The file is not on this computer: keep the name, compare against the settings as
            // they were restored.
            restored.name = name;
            restored.category = userCategory;
            restored.file = fileForName (name);
            restoredReference = currentValues();
        }
    }

    {
        const juce::ScopedLock sl (lock);
        current = restored;
        reference = restoredReference;
        program.store (juce::jlimit (0, juce::jmax (0, (int) factory.size() - 1), savedProgram));
    }

    sendChangeMessage();
}

const PresetManager::Definition* PresetManager::factoryByName (const juce::String& name) const
{
    for (const auto& definition : factory)
        if (definition.info.name == name)
            return &definition;

    return nullptr;
}

} // namespace presets
