#include "LicenceManager.h"

#include <juce_cryptography/juce_cryptography.h>

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace activation
{

namespace licence = lufsmaxx::licence;

namespace
{
    constexpr const char* supportEmail = "support@anymeansaudio.com";
    constexpr const char* unreachable = "Couldn't reach the server - check your connection and try again.";

    constexpr int maxServerTextLength = 300;
    constexpr juce::int64 maxSettingsFileBytes = 64 * 1024;

    namespace field
    {
        constexpr const char* root            = "LufsMaxxActivation";
        constexpr const char* formatVersion   = "formatVersion";
        constexpr const char* key             = "key";
        constexpr const char* activationToken = "activationToken";
        constexpr const char* licence         = "licence";
        constexpr const char* signature       = "signature";
    }

    /** What the activation file holds. Any field may be empty. */
    struct Stored
    {
        juce::String key, activationToken, licence, signature;
    };

    std::string utf8 (const juce::String& s)    { return s.toStdString(); }

    /** The key in display form, or empty if it is not a key. */
    juce::String displayKey (const juce::String& key)
    {
        const auto normalised = licence::normaliseKey (utf8 (key));
        return normalised ? juce::String (licence::formatKey (*normalised)) : juce::String();
    }

    /** The "error" or "message" text of a JSON reply, cleaned up for display; empty if none. */
    juce::String serverText (const juce::String& body)
    {
        const auto reply = juce::JSON::parse (body);

        for (const auto* name : { "error", "message" })
        {
            const auto value = reply.getProperty (name, {});

            if (! value.isString())
                continue;

            juce::String text;

            for (auto c : value.toString())
                text += (c < 0x20 || c == 0x7f) ? juce::juce_wchar (' ') : c;

            text = text.trim();

            if (text.length() > maxServerTextLength)
                text = text.substring (0, maxServerTextLength).trimEnd() + "...";

            if (text.isNotEmpty())
                return text;
        }

        return {};
    }

    juce::String sentence (juce::String text)
    {
        text = text.trim();
        return text.isEmpty() || text.endsWithChar ('.') || text.endsWithChar ('!') || text.endsWithChar ('?')
                   ? text : text + ".";
    }

    juce::String toJson (std::initializer_list<std::pair<const char*, juce::String>> members)
    {
        auto object = std::make_unique<juce::DynamicObject>();

        for (const auto& [name, value] : members)
            object->setProperty (name, value);

        return juce::JSON::toString (juce::var (object.release()), true);
    }

    bool isSuccess (int status) noexcept    { return status >= 200 && status < 300; }
}

//==============================================================================
/** Activation files are shared by every instance in the process (and other processes). */
struct LicenceManager::Registry
{
    std::mutex fileMutex;                        // any thread: held while an activation file is read or written
    std::vector<LicenceManager*> managers;       // message thread only

    static Registry& get()
    {
        static Registry registry;
        return registry;
    }

    Stored read (const juce::File& file)
    {
        const std::scoped_lock lock (fileMutex);

        if (! file.existsAsFile() || file.getSize() > maxSettingsFileBytes)
            return {};

        const auto xml = juce::parseXML (file);

        if (xml == nullptr || ! xml->hasTagName (field::root))
            return {};

        return { xml->getStringAttribute (field::key),
                 xml->getStringAttribute (field::activationToken),
                 xml->getStringAttribute (field::licence),
                 xml->getStringAttribute (field::signature) };
    }

    /** Replaces the file in one step (temporary file, then a rename). */
    bool write (const juce::File& file, const Stored& stored)
    {
        const std::scoped_lock lock (fileMutex);

        if (! file.getParentDirectory().createDirectory().wasOk())
            return false;

        juce::XmlElement xml (field::root);
        xml.setAttribute (field::formatVersion, 1);

        const std::pair<const char*, const juce::String*> fields[] = {
            { field::key, &stored.key }, { field::activationToken, &stored.activationToken },
            { field::licence, &stored.licence }, { field::signature, &stored.signature } };

        for (const auto& [name, value] : fields)
            if (value->isNotEmpty())
                xml.setAttribute (name, *value);

        const juce::TemporaryFile temp (file);
        return xml.writeTo (temp.getFile()) && temp.overwriteTargetFileWithTemporary();
    }
};

//==============================================================================
struct LicenceManager::Outcome
{
    Result result;
    bool fileChanged = false;
};

/** One request to the store, on its own thread. */
class LicenceManager::Request final : public juce::Thread
{
public:
    Request (LicenceManager& m, bool activatingIn, juce::String keyIn)
        : juce::Thread ("LufsMaxx licence"), owner (m), weakOwner (&m),
          activating (activatingIn), key (std::move (keyIn))
    {
    }

    ~Request() override
    {
        stopThread (-1);   // the owner has already cancelled the transport, so this is short
    }

    void run() override
    {
        auto outcome = activating ? owner.runActivation (key) : owner.runDeactivation (key);

        juce::MessageManager::callAsync ([weak = weakOwner, outcome = std::move (outcome)]
        {
            if (auto* manager = weak.get())
                manager->finish (outcome);
        });
    }

private:
    const LicenceManager& owner;                     // outlives this thread: its destructor joins it
    const juce::WeakReference<LicenceManager> weakOwner;
    const bool activating;
    const juce::String key;
};

//==============================================================================
LicenceManager::LicenceManager (Config c, std::unique_ptr<HttpTransport> t)
    : config (std::move (c)),
      transport (std::move (t)),
      machineId (machineIdForThisComputer())
{
    JUCE_ASSERT_MESSAGE_THREAD
    jassert (transport != nullptr);

    Registry::get().managers.push_back (this);
    reload();
}

LicenceManager::~LicenceManager()
{
    JUCE_ASSERT_MESSAGE_THREAD

    masterReference.clear();   // a result still on its way to the message thread is dropped

    auto& managers = Registry::get().managers;
    managers.erase (std::remove (managers.begin(), managers.end(), this), managers.end());

    if (request != nullptr)
    {
        transport->cancel();
        request.reset();     // waits for the thread, which returns quickly once cancelled
    }
}

//==============================================================================
juce::String LicenceManager::machineIdForThisComputer()
{
    const auto raw = juce::SystemStats::getUniqueDeviceID().trim();

    if (raw.isEmpty())
        return {};

    return juce::SHA256 (raw.toUTF8()).toHexString().toLowerCase();
}

juce::File LicenceManager::defaultSettingsFile()
{
    auto folder = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);

   #if JUCE_MAC
    folder = folder.getChildFile ("Application Support");
   #endif

    // Same folder as the other AnyMeans Audio plug-ins: <app data>/Anymeans/LufsMaxx.activation.
    const auto file = folder.getChildFile ("Anymeans").getChildFile ("LufsMaxx.activation");

    // Versions up to 0.4.0 kept the activation in "AnyMeans Audio/LufsMaxx/activation.xml".
    // Copy it over once so an activated computer stays activated after the update.
    if (! file.existsAsFile())
    {
        const auto old = folder.getChildFile ("AnyMeans Audio").getChildFile ("LufsMaxx").getChildFile ("activation.xml");

        if (old.existsAsFile() && file.getParentDirectory().createDirectory().wasOk())
            old.copyFileTo (file);
    }

    return file;
}

//==============================================================================
void LicenceManager::reload()
{
    JUCE_ASSERT_MESSAGE_THREAD

    const auto stored = Registry::get().read (config.settingsFile);

    const auto valid = stored.licence.isNotEmpty() && stored.signature.isNotEmpty()
                    && licence::check (utf8 (stored.licence), utf8 (stored.signature), utf8 (config.productId),
                                       utf8 (stored.key), utf8 (machineId), config.publicKey) == licence::Status::Valid;

    setState (valid ? State::Activated : State::NotActivated, displayKey (stored.key));
}

void LicenceManager::setState (State newState, const juce::String& key)
{
    const auto changed = newState != state.load() || key != storedKey;

    state.store (newState);
    storedKey = key;

    if (processingFlag != nullptr)
        processingFlag->store (newState == State::Activated);

    if (changed)
        listeners.call ([] (Listener& l) { l.licenceChanged(); });
}

void LicenceManager::bindProcessingFlag (std::atomic<bool>& flag)
{
    processingFlag = &flag;
    flag.store (isActivated());
}

//==============================================================================
bool LicenceManager::activate (const juce::String& keyAsTyped, Callback callback)
{
    return start (std::make_unique<Request> (*this, true, keyAsTyped), std::move (callback));
}

bool LicenceManager::deactivate (Callback callback)
{
    if (! isActivated() || storedKey.isEmpty())
        return false;

    return start (std::make_unique<Request> (*this, false, storedKey), std::move (callback));
}

bool LicenceManager::start (std::unique_ptr<Request> newRequest, Callback callback)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (request != nullptr)
        return false;

    request = std::move (newRequest);
    pendingCallback = std::move (callback);
    request->startThread();

    listeners.call ([] (Listener& l) { l.licenceChanged(); });
    return true;
}

void LicenceManager::finish (const Outcome& outcome)
{
    JUCE_ASSERT_MESSAGE_THREAD

    request.reset();   // the thread has posted this as its last act; this only waits for it to end
    const auto callback = std::exchange (pendingCallback, nullptr);

    // Every instance using this file (this one included) follows the change.
    if (outcome.fileChanged)
        for (auto* manager : std::vector<LicenceManager*> (Registry::get().managers))
            if (manager->config.settingsFile == config.settingsFile)
                manager->reload();

    listeners.call ([] (Listener& l) { l.licenceChanged(); });   // no longer busy

    if (callback != nullptr)
        callback (outcome.result);
}

//==============================================================================
LicenceManager::Outcome LicenceManager::runActivation (const juce::String& keyAsTyped) const
{
    Outcome outcome;
    auto& message = outcome.result.message;

    const auto key = displayKey (keyAsTyped);

    if (key.isEmpty())
    {
        message = "That doesn't look like a licence key. A key has 20 letters and digits, like XXXXX-XXXXX-XXXXX-XXXXX.";
        return outcome;
    }

    if (machineId.isEmpty())
    {
        message = juce::String ("LufsMaxx couldn't identify this computer, so it can't be activated here. Please contact ")
                  + supportEmail + ".";
        return outcome;
    }

    const auto response = transport->post (config.storeUrl.trimCharactersAtEnd ("/") + "/api/activate",
                                           toJson ({ { "key", keyAsTyped },
                                                     { "machineId", machineId },
                                                     { "productId", config.productId } }),
                                           requestTimeoutMs);

    if (! response.reached)
    {
        message = unreachable;
        return outcome;
    }

    const auto text = serverText (response.body);

    if (response.status == 409)
    {
        message = sentence (text.isNotEmpty() ? text : "This key is already active on another computer")
                  + " Deactivate it there (About and settings > Deactivate), or contact " + supportEmail + ".";
        return outcome;
    }

    if (response.status == 403)
    {
        message = sentence (text.isNotEmpty() ? text : "This key is not valid for LufsMaxx");
        return outcome;
    }

    if (! isSuccess (response.status))
    {
        message = "The store couldn't activate this key (error " + juce::String (response.status) + ")"
                  + (text.isNotEmpty() ? ": " + sentence (text) : juce::String (".")) + " Please try again later.";
        return outcome;
    }

    const auto reply = juce::JSON::parse (response.body);
    const auto licenceText = reply.getProperty ("license", {});
    const auto signature = reply.getProperty ("signature", {});
    const auto token = reply.getProperty ("activationToken", {});

    if (! licenceText.isString() || ! signature.isString())
    {
        message = "The store's reply could not be read. Nothing was saved. Please try again.";
        return outcome;
    }

    // Nothing is stored unless the reply is a licence that will verify on every launch.
    const auto status = licence::check (utf8 (licenceText.toString()), utf8 (signature.toString()),
                                        utf8 (config.productId), utf8 (keyAsTyped), utf8 (machineId),
                                        config.publicKey);

    if (status != licence::Status::Valid)
    {
        message = juce::String ("The store's reply did not pass verification (") + licence::describe (status)
                  + "). Nothing was saved. Please try again, or contact " + supportEmail + ".";
        return outcome;
    }

    const Stored stored { key, token.isString() ? token.toString() : juce::String(),
                          licenceText.toString(), signature.toString() };

    if (! Registry::get().write (config.settingsFile, stored))
    {
        message = "LufsMaxx couldn't save its activation to " + config.settingsFile.getFullPathName()
                  + ". Please check that this folder can be written to, and try again.";
        return outcome;
    }

    outcome.fileChanged = true;
    outcome.result = { true, "LufsMaxx is activated on this computer. Thank you!" };
    return outcome;
}

LicenceManager::Outcome LicenceManager::runDeactivation (const juce::String& key) const
{
    Outcome outcome;
    auto& message = outcome.result.message;
    const juce::String kept (" LufsMaxx stays activated on this computer.");

    const auto response = transport->post (config.storeUrl.trimCharactersAtEnd ("/") + "/api/deactivate",
                                           toJson ({ { "key", key }, { "machineId", machineId } }),
                                           requestTimeoutMs);

    if (! response.reached)
    {
        message = juce::String (unreachable) + kept;
        return outcome;
    }

    if (! isSuccess (response.status))
    {
        const auto text = serverText (response.body);
        message = sentence (text.isNotEmpty() ? text : "The store couldn't deactivate this key (error "
                                                       + juce::String (response.status) + ")")
                  + kept + " If this keeps happening, contact " + supportEmail + ".";
        return outcome;
    }

    // Released at the store: forget the activation, keep the key for next time. If the file
    // cannot be rewritten it is removed, so the activation is gone either way.
    auto& registry = Registry::get();

    if (! registry.write (config.settingsFile, Stored { key, {}, {}, {} }))
    {
        const std::scoped_lock lock (registry.fileMutex);
        config.settingsFile.deleteFile();
    }

    outcome.fileChanged = true;
    outcome.result = { true, "LufsMaxx is deactivated on this computer. The key can now be activated on another one." };
    return outcome;
}

} // namespace activation
