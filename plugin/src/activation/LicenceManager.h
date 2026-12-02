#pragma once

#include <atomic>
#include <functional>
#include <memory>

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include "HttpTransport.h"
#include "lufsmaxx/Licence.h"

namespace activation
{

/** Licence activation with the AnyMeans Audio store: one key per computer.

    On construction the stored activation is read and verified offline (no network): the plug-in
    is Activated only when the store's signature verifies and the licence is for this product,
    the stored key and this computer. activate() and deactivate() talk to the store on a
    background thread and report back on the message thread.

    The settings file holds key, activationToken, licence and signature. It is written atomically
    and shared by every instance: when one instance activates or deactivates, the others in the
    same process follow at once; instances in other processes see it when their editor next
    opens (reload()).

    Message thread only, except getState() / isActivated(), which any thread may call. Safe to
    destroy while a request runs: the request is cancelled and its callback never arrives. */
class LicenceManager
{
public:
    struct Config
    {
        juce::String storeUrl;                    ///< e.g. "https://store.example" (no trailing path)
        juce::String productId;
        lufsmaxx::licence::PublicKey publicKey {};
        juce::File settingsFile;
    };

    enum class State { NotActivated, Activated };

    struct Result
    {
        bool success = false;
        juce::String message;                     ///< for the user, in plain English
    };

    using Callback = std::function<void (const Result&)>;

    /** Told on the message thread when the state, the stored key or the busy flag changes. */
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void licenceChanged() = 0;
    };

    explicit LicenceManager (Config, std::unique_ptr<HttpTransport> = createJuceHttpTransport());
    ~LicenceManager();

    State getState() const noexcept           { return state.load(); }
    bool isActivated() const noexcept         { return getState() == State::Activated; }

    /** True while a request to the store is running. */
    bool isBusy() const noexcept              { return request != nullptr; }

    /** The stored key in display form (XXXXX-XXXXX-XXXXX-XXXXX), or empty. */
    juce::String getStoredKey() const         { return storedKey; }

    /** SHA-256 of this computer's ID, lower-case hex; empty if the computer gave no ID. */
    const juce::String& getMachineId() const noexcept   { return machineId; }

    /** Activates `keyAsTyped` on this computer. Returns false (and does nothing) while another
        request runs. The callback is called on the message thread unless this manager has been
        destroyed by then. Nothing is stored unless the store's reply verifies. */
    bool activate (const juce::String& keyAsTyped, Callback);

    /** Releases this computer's activation at the store, then removes the token, licence and
        signature (the key stays, to make activating again easy). If the store cannot be reached
        the activation is kept. Returns false while another request runs or when not activated. */
    bool deactivate (Callback);

    /** Reads and verifies the settings file again (another process may have changed it). */
    void reload();

    /** Keeps `flag` equal to isActivated() from now on (the processor's processingEnabled). */
    void bindProcessingFlag (std::atomic<bool>& flag);

    void addListener (Listener* l)            { listeners.add (l); }
    void removeListener (Listener* l)         { listeners.remove (l); }

    //==============================================================================
    /** SHA-256 (lower-case hex) of juce::SystemStats::getUniqueDeviceID(); empty if that is
        empty. The raw ID never leaves this function. */
    static juce::String machineIdForThisComputer();

    /** <user application data>/AnyMeans Audio/LufsMaxx/activation.xml (on macOS under
        ~/Library/Application Support). */
    static juce::File defaultSettingsFile();

    static constexpr int requestTimeoutMs = 10000;

private:
    class Request;
    struct Outcome;
    struct Registry;

    Outcome runActivation (const juce::String& keyAsTyped) const;    // background thread
    Outcome runDeactivation (const juce::String& key) const;         // background thread
    bool start (std::unique_ptr<Request>, Callback);
    void finish (const Outcome&);
    void setState (State, const juce::String& key);

    const Config config;
    const std::unique_ptr<HttpTransport> transport;
    const juce::String machineId;

    std::atomic<State> state { State::NotActivated };
    std::atomic<bool>* processingFlag = nullptr;
    juce::String storedKey;

    std::unique_ptr<Request> request;
    Callback pendingCallback;
    juce::ListenerList<Listener> listeners;

    JUCE_DECLARE_WEAK_REFERENCEABLE (LicenceManager)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LicenceManager)
};

} // namespace activation
