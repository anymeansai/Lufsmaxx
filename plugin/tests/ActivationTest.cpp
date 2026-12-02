// Tests for activation::LicenceManager: a fake store (its own HTTP transport and its own Ed25519
// key pair) and a temporary settings file. Nothing here touches the network.

#include <array>
#include <iostream>
#include <mutex>
#include <vector>

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include "activation/LicenceManager.h"
#include "monocypher-ed25519.h"

using activation::HttpResponse;
using activation::LicenceManager;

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

constexpr const char* productId = "prod_TestProduct01";
constexpr const char* storeUrl = "https://store.invalid";
const juce::String typedKey ("abcde-12345 fghij-67890");      // as a user might type it
const juce::String displayKey ("ABCDE-12345-FGHIJ-67890");
const juce::String signedKey ("ABCDE12345FGHIJ67890");
const juce::String unreachable ("Couldn't reach the server - check your connection and try again.");

//==============================================================================
struct KeyPair
{
    std::array<std::uint8_t, 64> secret {};
    lufsmaxx::licence::PublicKey publicKey {};

    explicit KeyPair (std::uint8_t seedByte)
    {
        std::uint8_t seed[32];
        std::fill (std::begin (seed), std::end (seed), seedByte);
        crypto_ed25519_key_pair (secret.data(), publicKey.data(), seed);
    }

    juce::String sign (const juce::String& text) const
    {
        const auto bytes = text.toStdString();
        std::uint8_t signature[64];
        crypto_ed25519_sign (signature, secret.data(), reinterpret_cast<const std::uint8_t*> (bytes.data()), bytes.size());
        return juce::Base64::toBase64 (signature, sizeof (signature));
    }
};

juce::String licenceFor (const juce::String& product, const juce::String& key, const juce::String& machine)
{
    return "AMLIC1|" + product + "|" + key + "|" + machine + "|2026-12-02T10:00:00Z";
}

juce::String json (std::initializer_list<std::pair<const char*, juce::String>> members)
{
    auto object = std::make_unique<juce::DynamicObject>();

    for (const auto& [name, value] : members)
        object->setProperty (name, value);

    return juce::JSON::toString (juce::var (object.release()), true);
}

HttpResponse reply (int status, const juce::String& body)    { return { true, status, body }; }

HttpResponse signedReply (const KeyPair& signer, const juce::String& licence)
{
    return reply (200, json ({ { "license", licence }, { "signature", signer.sign (licence) }, { "activationToken", "tok-1" } }));
}

//==============================================================================
/** The fake store. */
class FakeTransport final : public activation::HttpTransport
{
public:
    struct Sent { juce::String url, body; };

    std::function<HttpResponse (const juce::String& url)> respond;
    bool blockUntilCancelled = false;
    std::atomic<bool> cancelled { false };

    HttpResponse post (const juce::String& url, const juce::String& body, int) override
    {
        {
            const std::scoped_lock lock (mutex);
            sent.push_back ({ url, body });
        }

        if (blockUntilCancelled)
        {
            released.wait (10000);
            return {};
        }

        return respond != nullptr ? respond (url) : HttpResponse {};
    }

    void cancel() override
    {
        cancelled = true;
        released.signal();
    }

    std::vector<Sent> getSent()
    {
        const std::scoped_lock lock (mutex);
        return sent;
    }

private:
    std::mutex mutex;
    std::vector<Sent> sent;
    juce::WaitableEvent released;
};

//==============================================================================
bool pumpUntil (const std::function<bool()>& done, int timeoutMs = 5000)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;

    while (! done())
    {
        if (juce::Time::getMillisecondCounter() > end)
            return false;

        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    }

    return true;
}

struct Fixture
{
    Fixture()
    {
        folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                     .getNonexistentChildFile ("lufsmaxx-activation-test", "");
        file = folder.getChildFile ("AnyMeans Audio").getChildFile ("LufsMaxx").getChildFile ("activation.xml");
    }

    ~Fixture()   { folder.deleteRecursively(); }

    std::unique_ptr<LicenceManager> make (FakeTransport*& transport) const
    {
        auto t = std::make_unique<FakeTransport>();
        transport = t.get();
        return std::make_unique<LicenceManager> (LicenceManager::Config { storeUrl, productId, store.publicKey, file }, std::move (t));
    }

    std::unique_ptr<LicenceManager> make() const
    {
        FakeTransport* unused = nullptr;
        return make (unused);
    }

    /** Writes a settings file by hand, in the manager's format. */
    void write (const juce::String& key, const juce::String& licence, const juce::String& signature) const
    {
        file.getParentDirectory().createDirectory();
        juce::XmlElement xml ("LufsMaxxActivation");
        xml.setAttribute ("key", key);
        xml.setAttribute ("activationToken", "tok-1");
        xml.setAttribute ("licence", licence);
        xml.setAttribute ("signature", signature);
        xml.writeTo (file);
    }

    std::unique_ptr<juce::XmlElement> stored() const    { return juce::parseXML (file); }

    juce::File folder, file;
    KeyPair store { 7 };
    juce::String machine = LicenceManager::machineIdForThisComputer();
    juce::String goodLicence = licenceFor (productId, signedKey, machine);
};

LicenceManager::Result run (LicenceManager& manager, bool activating, const juce::String& key = typedKey)
{
    bool called = false;
    LicenceManager::Result result;
    const auto callback = [&] (const LicenceManager::Result& r) { called = true; result = r; };

    expect (activating ? manager.activate (key, callback) : manager.deactivate (callback), "request starts");
    expect (pumpUntil ([&] { return called; }), "callback arrives");
    return result;
}

//==============================================================================
void testMachineId()
{
    const Fixture f;
    const auto raw = juce::SystemStats::getUniqueDeviceID();

    expect (f.machine.length() == 64 && f.machine.containsOnly ("0123456789abcdef"), "machine ID is 64 lower-case hex digits");
    expect (f.machine == LicenceManager::machineIdForThisComputer(), "machine ID is stable");
    expect (raw.isNotEmpty() && ! f.machine.containsIgnoreCase (raw), "machine ID is a hash, not the raw ID");
}

void testActivation()
{
    const Fixture f;
    std::atomic<bool> processing { true };
    FakeTransport* transport = nullptr;
    auto manager = f.make (transport);
    manager->bindProcessingFlag (processing);

    expect (! manager->isActivated() && ! processing, "starts not activated, processing off");

    transport->respond = [&] (const juce::String&) { return signedReply (f.store, f.goodLicence); };
    const auto result = run (*manager, true);

    expect (result.success, "activation succeeds: " + result.message);
    expect (manager->isActivated() && processing, "activated, processing on");
    expect (manager->getStoredKey() == displayKey, "key stored in display form");

    const auto sent = transport->getSent();
    expect (sent.size() == 1 && sent[0].url == juce::String (storeUrl) + "/api/activate", "POST to /api/activate");

    const auto body = sent.empty() ? juce::var() : juce::JSON::parse (sent[0].body);
    expect (body["key"] == typedKey && body["machineId"] == f.machine && body["productId"] == productId,
            "body has the key as typed, the hashed machine ID and the product ID");

    const auto xml = f.stored();
    expect (xml != nullptr && xml->getStringAttribute ("key") == displayKey
                && xml->getStringAttribute ("activationToken") == "tok-1"
                && xml->getStringAttribute ("licence") == f.goodLicence
                && xml->getStringAttribute ("signature").isNotEmpty(),
            "key, token, licence and signature saved");
    expect (! f.file.loadFileAsString().containsIgnoreCase (juce::SystemStats::getUniqueDeviceID()), "raw device ID not stored");
    expect (f.file.getParentDirectory().getNumberOfChildFiles (juce::File::findFiles) == 1, "no temporary file left behind");

    FakeTransport* offline = nullptr;
    const auto second = f.make (offline);
    expect (second->isActivated() && offline->getSent().empty(), "a new manager reads it back as Activated, offline");
}

void testRefusals()
{
    struct Case { HttpResponse response; juce::StringArray mustContain; juce::String name; };

    const Fixture f;
    const KeyPair stranger { 9 };
    const auto tampered = f.goodLicence.replace ("2026-12-02", "2027-12-02");
    const auto badSignature = reply (200, json ({ { "license", tampered }, { "signature", f.store.sign (f.goodLicence) } }));

    const Case cases[] = {
        { reply (403, R"({"error":"Invalid licence key"})"), { "Invalid licence key" }, "403" },
        { reply (409, R"({"message":"Key already active on another machine"})"),
          { "Key already active on another machine", "support@anymeansaudio.com" }, "409" },
        { reply (500, R"({"error":"Database busy"})"), { "500", "Database busy" }, "500" },
        { HttpResponse {}, { unreachable }, "transport failure" },
        { signedReply (stranger, f.goodLicence), { "verification" }, "signed with another key" },
        { badSignature, { "verification" }, "signature over different text" },
        { signedReply (f.store, licenceFor (productId, signedKey, juce::String::repeatedString ("0", 64))), { "verification" }, "other machine" },
        { signedReply (f.store, licenceFor ("prod_SomethingElse", signedKey, f.machine)), { "verification" }, "other product" },
        { signedReply (f.store, licenceFor (productId, "ZZZZZ12345FGHIJ67890", f.machine)), { "verification" }, "other key" },
        { reply (200, "<html>not json</html>"), { "could not be read" }, "reply not JSON" },
    };

    for (const auto& c : cases)
    {
        FakeTransport* transport = nullptr;
        auto manager = f.make (transport);
        transport->respond = [&] (const juce::String&) { return c.response; };

        const auto result = run (*manager, true);

        expect (! result.success && ! manager->isActivated(), c.name + ": refused");
        expect (! f.file.exists(), c.name + ": nothing stored");

        for (const auto& text : c.mustContain)
            expect (result.message.contains (text), c.name + ": message contains \"" + text + "\" (got: " + result.message + ")");
    }

    // The user can always try again.
    FakeTransport* transport = nullptr;
    auto manager = f.make (transport);
    transport->respond = [] (const juce::String&) { return HttpResponse {}; };
    expect (run (*manager, true).message == unreachable, "offline: the spec's message exactly");
    transport->respond = [&] (const juce::String&) { return signedReply (f.store, f.goodLicence); };
    expect (run (*manager, true).success && manager->isActivated(), "retry after a failure succeeds");

    // A malformed key never reaches the store.
    FakeTransport* unused = nullptr;
    auto other = f.make (unused);
    expect (! run (*other, true, "ABCDE-12345").success && unused->getSent().empty(), "short key refused without a request");
}

void testStoredFiles()
{
    const Fixture f;
    const auto check = [&f] (const juce::String& what, bool activated)
    {
        expect (f.make()->isActivated() == activated, what);
    };

    f.write (displayKey, f.goodLicence, f.store.sign (f.goodLicence));
    check ("hand-written valid file reads as Activated", true);

    const auto other = licenceFor (productId, signedKey, juce::String::repeatedString ("ab", 32));
    f.write (displayKey, other, f.store.sign (other));
    check ("licence for another machine: NotActivated", false);

    const auto product = licenceFor ("prod_SomethingElse", signedKey, f.machine);
    f.write (displayKey, product, f.store.sign (product));
    check ("licence for another product: NotActivated", false);

    f.write ("ZZZZZ-12345-FGHIJ-67890", f.goodLicence, f.store.sign (f.goodLicence));
    check ("stored key differs from the licence's key: NotActivated", false);

    f.write (displayKey, f.goodLicence, KeyPair (9).sign (f.goodLicence));
    check ("signature by another key: NotActivated", false);

    f.write (displayKey, f.goodLicence, f.store.sign (f.goodLicence));
    const auto full = f.file.loadFileAsString();

    f.file.replaceWithText (full.substring (0, full.length() / 2));
    check ("truncated file: NotActivated", false);

    f.file.replaceWithText (full.replace ("signature=", "sig="));
    check ("signature missing: NotActivated", false);

    f.file.replaceWithText (full.replace ("LufsMaxxActivation", "SomethingElse"));
    check ("wrong root element: NotActivated", false);

    f.file.replaceWithText ({});
    check ("empty file: NotActivated", false);

    juce::MemoryBlock garbage;
    for (int i = 0; i < 4096; ++i)
        garbage.append (&i, 1);
    f.file.replaceWithData (garbage.getData(), garbage.getSize());
    check ("binary garbage: NotActivated", false);
}

void testDeactivation()
{
    const Fixture f;
    std::atomic<bool> processing { false };
    FakeTransport* transport = nullptr;
    auto manager = f.make (transport);
    manager->bindProcessingFlag (processing);
    auto sibling = f.make();   // another instance in the same process

    transport->respond = [&] (const juce::String& url)
    {
        return url.endsWith ("/api/activate") ? signedReply (f.store, f.goodLicence) : reply (200, R"({"ok":true})");
    };

    expect (run (*manager, true).success && sibling->isActivated(), "activation reaches the other instance");

    // Store unreachable: everything stays.
    auto respond = transport->respond;
    transport->respond = [] (const juce::String&) { return HttpResponse {}; };
    auto result = run (*manager, false);
    expect (! result.success && result.message.contains (unreachable) && result.message.contains ("stays activated"),
            "offline deactivation is refused and says so: " + result.message);
    expect (manager->isActivated() && processing && f.stored()->getStringAttribute ("licence").isNotEmpty(),
            "offline deactivation keeps the activation");

    // Store refuses: everything stays too.
    transport->respond = [] (const juce::String&) { return reply (404, R"({"error":"No such activation"})"); };
    result = run (*manager, false);
    expect (! result.success && result.message.contains ("No such activation") && manager->isActivated(),
            "refused deactivation keeps the activation");

    transport->respond = respond;
    result = run (*manager, false);
    expect (result.success && ! manager->isActivated() && ! processing, "deactivated, processing off");
    expect (! sibling->isActivated(), "deactivation reaches the other instance");

    const auto sent = transport->getSent();
    const auto body = juce::JSON::parse (sent.back().body);
    expect (sent.back().url == juce::String (storeUrl) + "/api/deactivate", "POST to /api/deactivate");
    expect (body["key"] == displayKey && body["machineId"] == f.machine && ! body.hasProperty ("productId"),
            "deactivation body has the stored key and the machine ID");

    const auto xml = f.stored();
    expect (xml != nullptr && xml->getStringAttribute ("key") == displayKey && ! xml->hasAttribute ("licence")
                && ! xml->hasAttribute ("signature") && ! xml->hasAttribute ("activationToken"),
            "token, licence and signature removed, key kept");
    expect (! f.make()->isActivated() && f.make()->getStoredKey() == displayKey, "a new manager reads NotActivated");
    expect (! manager->deactivate ({}), "nothing left to deactivate");
}

void testDestroyWhileBusy()
{
    const Fixture f;
    bool called = false;

    {
        FakeTransport* transport = nullptr;
        auto manager = f.make (transport);
        transport->blockUntilCancelled = true;

        expect (manager->activate (typedKey, [&] (const LicenceManager::Result&) { called = true; }), "request starts");
        expect (manager->isBusy() && ! manager->activate (typedKey, {}), "a second request is refused while busy");
        juce::Thread::sleep (50);

        const auto start = juce::Time::getMillisecondCounter();
        manager.reset();
        expect (juce::Time::getMillisecondCounter() - start < 2000, "destroying during a request does not hang");
    }

    {
        // A transport that ignores cancel() and answers late: the destructor waits for it.
        FakeTransport* transport = nullptr;
        auto manager = f.make (transport);
        transport->respond = [&] (const juce::String&)
        {
            juce::Thread::sleep (300);
            return signedReply (f.store, f.goodLicence);
        };

        expect (manager->activate (typedKey, [&] (const LicenceManager::Result&) { called = true; }), "request starts");
        juce::Thread::sleep (50);
        manager.reset();
    }

    pumpUntil ([] { return false; }, 300);
    expect (! called, "no callback into a destroyed manager");
}
} // namespace

//==============================================================================
int main (int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI messageThread;

    // Support aid: the hashed ID this computer sends to the store.
    if (argc > 1 && juce::String (argv[1]) == "--machine-id")
    {
        std::cout << LicenceManager::machineIdForThisComputer() << "\n";
        return 0;
    }

    const std::pair<const char*, void (*)()> tests[] = {
        { "machine ID", testMachineId },
        { "activation", testActivation },
        { "refusals", testRefusals },
        { "stored files", testStoredFiles },
        { "deactivation", testDeactivation },
        { "destroy while busy", testDestroyWhileBusy },
    };

    for (const auto& [name, test] : tests)
    {
        const auto before = failures;
        test();
        std::cout << (failures == before ? "pass  " : "FAIL  ") << name << "\n";
    }

    std::cout << checks << " checks, " << failures << " failed\n";
    return failures == 0 ? 0 : 1;
}
