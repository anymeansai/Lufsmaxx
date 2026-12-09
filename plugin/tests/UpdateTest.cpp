// Tests for the update check: the rules, the settings file and the checker, with a fake store
// (its own transport), temporary settings files and a fake clock. Nothing here touches the
// network.

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <vector>

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

#include "update/UpdateChecker.h"
#include "update/UpdateRules.h"
#include "update/UpdateSettings.h"

using activation::HttpResponse;
using namespace update;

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
constexpr const char* storeBase = "https://store.invalid";
constexpr const char* expectedUrl = "https://store.invalid/api/version?product=prod_TestProduct01";
constexpr const char* windowsUrl = "https://downloads.example.invalid/LufsMaxx-0.10.2-Windows.exe";
constexpr const char* macUrl = "https://dl.example.invalid/LufsMaxx-0.10.2-macOS.pkg";
constexpr const char* notesUrl = "https://www.example.invalid/lufsmaxx";
constexpr juce::int64 hour = 60 * 60 * 1000;
constexpr juce::int64 day = 24 * hour;
constexpr juce::int64 t0 = 1765000000000;   // December 2025

const juce::String ellipsis (juce::CharPointer_UTF8 ("\xe2\x80\xa6"));

juce::String withChar (const juce::String& before, juce::juce_wchar c, const juce::String& after)
{
    return before + juce::String::charToString (c) + after;
}

//==============================================================================
// Replies

/** The store's reply for a newer LufsMaxx, as the spec's example; `changes` set or remove fields
    (a void var with remove = true takes the field out). */
juce::String replyJson (std::initializer_list<std::pair<const char*, juce::var>> changes = {},
                        std::initializer_list<const char*> removed = {})
{
    juce::DynamicObject::Ptr o (new juce::DynamicObject());
    o->setProperty ("ok", true);
    o->setProperty ("product", "LufsMaxx");
    o->setProperty ("latestVersion", "0.10.2");
    o->setProperty ("downloadUrl", windowsUrl);
    o->setProperty ("downloadUrlMac", macUrl);
    o->setProperty ("notesUrl", notesUrl);
    o->setProperty ("message", juce::var());

    for (const auto& [name, value] : changes)
        o->setProperty (name, value);

    for (const auto* name : removed)
        o->removeProperty (name);

    return juce::JSON::toString (juce::var (o.get()), true);
}

HttpResponse ok (const juce::String& body)    { return { true, 200, body }; }

//==============================================================================
/** What every transport of one test shares: the replies, the counters and the latch. */
struct Store
{
    enum class Mode
    {
        answer,                ///< respond() at once (after answerDelayMs, which ignores cancel)
        blockUntilCancelled,   ///< waits until cancel()
        blockUntilReleased,    ///< waits until release() or cancel(), then respond()
        ignoreTimeout          ///< waits until cancel(): only the watchdog can end it
    };

    std::function<HttpResponse (const juce::String& url)> respond = [] (const juce::String&) { return ok (replyJson()); };
    std::atomic<Mode> mode { Mode::answer };
    std::atomic<int> answerDelayMs { 0 };

    std::atomic<int> gets { 0 }, posts { 0 }, cancels { 0 }, transports { 0 };
    std::atomic<bool> getStarted { false };
    juce::WaitableEvent released { true };   // manual reset

    std::vector<juce::String> urls()
    {
        const std::scoped_lock lock (mutex);
        return sent;
    }

    void record (const juce::String& url)
    {
        const std::scoped_lock lock (mutex);
        sent.push_back (url);
    }

    void reset()
    {
        const std::scoped_lock lock (mutex);
        sent.clear();
        gets = posts = cancels = transports = 0;
        getStarted = false;
        mode = Mode::answer;
        answerDelayMs = 0;
        released.reset();
        respond = [] (const juce::String&) { return ok (replyJson()); };
    }

private:
    std::mutex mutex;
    std::vector<juce::String> sent;
};

class FakeTransport final : public activation::HttpTransport
{
public:
    explicit FakeTransport (Store& s) : store (s)   { ++store.transports; }

    HttpResponse post (const juce::String&, const juce::String&, int) override
    {
        ++store.posts;
        return {};
    }

    HttpResponse get (const juce::String& url, int) override
    {
        store.record (url);
        ++store.gets;
        store.getStarted = true;

        switch (store.mode.load())
        {
            case Store::Mode::answer:
                if (store.answerDelayMs > 0)
                    juce::Thread::sleep (store.answerDelayMs);   // ignores cancel()
                return store.respond (url);

            case Store::Mode::blockUntilReleased:
                while (! cancelled && ! store.released.wait (5)) {}
                return cancelled ? HttpResponse {} : store.respond (url);

            case Store::Mode::blockUntilCancelled:
            case Store::Mode::ignoreTimeout:
                cancelledEvent.wait (20000);
                return {};
        }

        return {};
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

struct Counter final : Checker::Listener
{
    int calls = 0;
    void updateNoticeChanged() override   { ++calls; }
};

/** A temporary folder with Anymeans/LufsMaxx/Settings.xml in it, a fake store and a fake clock. */
struct Fixture
{
    Fixture()
    {
        folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("lufsmaxx-update-test", "");
        file = folder.getChildFile ("Anymeans").getChildFile ("LufsMaxx").getChildFile ("Settings.xml");
    }

    ~Fixture()   { folder.deleteRecursively(); }

    Checker::Config config()
    {
        Checker::Config c;
        c.url = versionUrl (storeBase, productId);
        c.currentVersion = "0.4.1";
        c.platform = Platform::other;
        c.settingsFile = file;
        c.makeTransport = [this] { return std::make_unique<FakeTransport> (store); };
        c.now = [this] { return clock.load(); };
        c.startDelayMs = 1;
        c.timeoutMs = 200;
        return c;
    }

    std::unique_ptr<Checker> make()   { return std::make_unique<Checker> (config()); }

    /** Opens an editor (as far as the checker knows) and waits for the run to end. */
    static bool run (Checker& checker, int timeoutMs = 5000)
    {
        checker.editorOpened();
        return pumpUntil ([&checker] { return ! checker.isBusy(); }, timeoutMs);
    }

    /** A fresh start: no settings file, the store's counters back to 0, the clock at t0. */
    void fresh()
    {
        folder.deleteRecursively();
        store.reset();
        clock = t0;
    }

    juce::String value (const char* name) const   { return rawValue (file, name); }

    static juce::String rawValue (const juce::File& f, const char* name)
    {
        juce::PropertiesFile::Options options;
        options.millisecondsBeforeSaving = -1;
        juce::PropertiesFile p (f, options);
        return p.getValue (name);
    }

    /** Writes values into the file by hand, as a user or another program might. */
    void writeRaw (std::initializer_list<std::pair<const char*, juce::String>> values) const
    {
        file.getParentDirectory().createDirectory();
        juce::PropertiesFile::Options options;
        options.millisecondsBeforeSaving = -1;
        juce::PropertiesFile p (file, options);

        for (const auto& [name, v] : values)
            p.setValue (name, v);

        p.save();
    }

    juce::File folder, file;
    Store store;
    std::atomic<juce::int64> clock { t0 };
};

Reply newerReply (const juce::String& version = "0.10.2")
{
    return { version, windowsUrl, macUrl, notesUrl, {} };
}

//==============================================================================
// 1. Versions
void testVersions()
{
    const auto cmp = [] (const char* a, const char* b) { return compareVersions (a, b); };

    expect (cmp ("0.4.1", "0.10.2") == -1, "0.4.1 < 0.10.2 (numeric, not text)");
    expect (cmp ("0.10.2", "0.4.1") == 1, "0.10.2 > 0.4.1");
    expect (cmp ("1.0", "1.0.0") == 0 && cmp ("1.0.0", "1.0") == 0, "1.0 == 1.0.0 both ways");
    expect (cmp ("1", "1.0.0.0") == 0, "1 == 1.0.0.0");
    expect (cmp ("v1.2.3", "1.2.3") == 0 && cmp ("V1.2.3", "1.2.3") == 0, "a leading v is allowed");
    expect (cmp (" 1.2.3 ", "1.2.3") == 0, "surrounding spaces are allowed");
    expect (cmp ("0.4.10", "0.4.9") == 1, "0.4.10 > 0.4.9");
    expect (cmp ("2", "1.9.9") == 1, "2 > 1.9.9");
    expect (cmp ("1.2.3.4", "1.2.3") == 1, "1.2.3.4 > 1.2.3");
    expect (normaliseVersion ("v0.10.2") == "0.10.2" && normaliseVersion (" 0.10.2 ") == "0.10.2", "normalised: 0.10.2");

    for (const auto* bad : { "", "1..2", "1.", ".1", "1.2.x", "1.2.3-beta", "-1.0", "1.2.3.4.5", "1234567890", "abc", "1. 2", "v", "vv1.0" })
    {
        expect (! parseVersion (bad).has_value(), juce::String ("not a version: \"") + bad + "\"");
        expect (! compareVersions (bad, "1.0").has_value() && ! compareVersions ("1.0", bad).has_value(),
                juce::String ("no comparison with \"") + bad + "\"");
        expect (normaliseVersion (bad).isEmpty(), juce::String ("no normal form of \"") + bad + "\"");
    }
}

// 2. Replies
void testReplies()
{
    const auto example = parseReply (replyJson());
    expect (example.has_value() && example->latestVersion == "0.10.2" && example->downloadUrl == windowsUrl
            && example->downloadUrlMac == macUrl && example->notesUrl == notesUrl && example->message.isEmpty(),
            "the spec's example parses, with all three URLs");

    // The spec's example word for word (ArtFreq's fields).
    const auto artFreq = parseReply (R"({ "ok": true, "product": "ArtFreq", "latestVersion": "0.10.2",
        "downloadUrl": "https://downloads.anymeansaudio.com/ArtFreq-0.10.2-Windows.exe",
        "downloadUrlMac": "https://dl.anymeansaudio.com/ArtFreq-0.10.2-macOS.pkg",
        "notesUrl": "https://anymeansaudio.com/artfreq", "message": null })");
    expect (artFreq.has_value() && artFreq->downloadUrlMac == "https://dl.anymeansaudio.com/ArtFreq-0.10.2-macOS.pkg",
            "the spec's literal example parses");

    const auto nullLatest = parseReply (replyJson ({ { "latestVersion", juce::var() } }));
    expect (nullLatest.has_value() && nullLatest->latestVersion.isEmpty(), "latestVersion null: a good reply with no version");

    expect (! parseReply (replyJson ({}, { "latestVersion" })).has_value(), "latestVersion missing: not a reply");
    expect (! parseReply (replyJson ({ { "ok", false } })).has_value(), "ok false: not a reply");
    expect (! parseReply (replyJson ({}, { "ok" })).has_value(), "ok missing: not a reply");
    expect (! parseReply (replyJson ({ { "ok", "true" } })).has_value(), "ok \"true\" (a string): not a reply");
    expect (! parseReply (replyJson ({ { "ok", 1 } })).has_value(), "ok 1 (a number): not a reply");
    expect (! parseReply ("{bad json").has_value(), "bad JSON: not a reply");
    expect (! parseReply ("").has_value(), "empty body: not a reply");
    expect (! parseReply ("[]").has_value() && ! parseReply ("\"text\"").has_value() && ! parseReply ("42").has_value(),
            "not an object: not a reply");
    expect (! parseReply (replyJson ({ { "latestVersion", 0.5 } })).has_value(), "latestVersion a number: not a reply");
    expect (! parseReply (replyJson ({ { "latestVersion", "banana" } })).has_value(), "latestVersion not a version: not a reply");

    const auto big = replyJson ({ { "padding", juce::String::repeatedString ("x", 20000) } });
    expect (big.getNumBytesAsUTF8() > (size_t) maxReplyBytes && ! parseReply (big).has_value(), "a reply over 16 kB is ignored");

    const auto messageOf = [] (const juce::var& message)
    {
        const auto r = parseReply (replyJson ({ { "message", message } }));
        return r.has_value() ? r->message : juce::String ("(no reply)");
    };

    expect (messageOf (juce::var()).isEmpty(), "message null: empty");
    expect (messageOf (42).isEmpty(), "message a number: empty");

    const auto messy = "  New\nbuild\t\tout" + withChar ("", 0x2028, "now") + withChar (" ", 0x202e, "evil")
                       + withChar (" ", 0x200b, "") + withChar ("x", 0x2066, "y") + withChar ("", 0x7f, "z") + "  ";
    expect (messageOf (messy) == "New build out now evil xy z", "control, line-break, bidi and zero-width characters cleaned: \"" + messageOf (messy) + "\"");

    // Every other invisible format character (Unicode category Cf) goes too.
    const auto invisible = withChar ("a", 0x061c, "b") + withChar ("", 0x00ad, "c") + withChar ("", 0x180e, "d")
                           + withChar ("", 0x2060, "e") + withChar ("", 0x2064, "f") + withChar ("", 0xe0041, "g")
                           + withChar ("", 0xfff9, "h") + withChar ("", 0x206f, "i");
    expect (messageOf (invisible) == "abcdefghi", "Arabic letter mark, soft hyphen, word joiner, invisible operators and tags removed: \""
                                                  + messageOf (invisible) + "\"");
    expect (messageOf (juce::String (juce::CharPointer_UTF8 ("Caf\xc3\xa9 \xe2\x80\x94 \xe6\x96\xb0\xe7\x89\x88")))
                == juce::String (juce::CharPointer_UTF8 ("Caf\xc3\xa9 \xe2\x80\x94 \xe6\x96\xb0\xe7\x89\x88")),
            "visible non-ASCII text is kept");

    const auto longMessage = messageOf (juce::String::repeatedString ("a", 300));
    expect (longMessage.length() == maxMessageLength && longMessage.endsWith (ellipsis), "a 300-character message is cut to 120 with an ellipsis");
    const auto words = messageOf (juce::String::repeatedString ("abcdefgh ", 40));   // the 120th character is inside a word
    expect (words.length() == 13 * 9 && words.endsWith ("abcdefgh" + ellipsis),
            "a long message of words is cut before the word that does not fit: \"" + words + "\"");
    const auto sentences = messageOf (juce::String::repeatedString ("One two three. ", 10));
    expect (sentences.length() == 8 * 15 - 1 && sentences.endsWith ("three."), "a cut after a whole sentence has no ellipsis: \"" + sentences + "\"");
    expect (messageOf ("   \n\t ").isEmpty(), "a message of whitespace only: empty");
    expect (messageOf ("LufsMaxx 0.10.2 is out") == "LufsMaxx 0.10.2 is out", "a plain message is kept as sent");
}

// 3. URLs
void testUrls()
{
    for (const auto* good : { "https://dl.example.invalid/LufsMaxx-0.10.2-macOS.pkg", "HTTPS://x.invalid/a?b=1&c=2",
                              "https://x.invalid:8443/p#frag", "https://a-b.example.invalid" })
        expect (safeHttpsUrl (juce::String (good)) == good, juce::String ("kept: ") + good);

    expect (safeHttpsUrl (juce::String ("  https://x.invalid/a  ")) == "https://x.invalid/a", "surrounding spaces trimmed");

    for (const auto* bad : { "http://dl.example.invalid/a.pkg", "javascript:alert(1)", "ftp://x.invalid/a", "https://",
                             "https:///path", "https://a.invalid/a b", "https://a.invalid/\"x", "https://a.invalid/`x`",
                             "https://a.invalid/$(rm)", "https://a.invalid/a\\b", "https://user@a.invalid/",
                             "https://a.invalid/<x>", "https://a.invalid:/x", "https://a.invalid:123456/x", "file:///etc/passwd" })
        expect (safeHttpsUrl (juce::String (bad)).isEmpty(), juce::String ("dropped: ") + bad);

    expect (safeHttpsUrl (juce::String (juce::CharPointer_UTF8 ("https://a.invalid/caf\xc3\xa9"))).isEmpty(), "dropped: non-ASCII");
    expect (safeHttpsUrl ("https://a.invalid/" + juce::String::repeatedString ("a", 3000)).isEmpty(), "dropped: a 3000-character URL");
    expect (safeHttpsUrl (42).isEmpty() && safeHttpsUrl (juce::var()).isEmpty()
            && safeHttpsUrl (juce::var (new juce::DynamicObject())).isEmpty(), "dropped: not a string");
}

// 4. Download per platform
void testDownloadUrls()
{
    const auto full = newerReply();
    expect (downloadUrlFor (full, Platform::mac) == macUrl, "macOS: downloadUrlMac");
    expect (downloadUrlFor (full, Platform::windows) == windowsUrl, "Windows: downloadUrl");
    expect (downloadUrlFor (full, Platform::other) == notesUrl, "other (Linux): notesUrl");

    auto noMac = full;
    noMac.downloadUrlMac = {};
    expect (downloadUrlFor (noMac, Platform::mac) == notesUrl, "macOS without its URL: notesUrl");

    const auto httpMac = parseReply (replyJson ({ { "downloadUrlMac", "http://dl.example.invalid/a.pkg" } }));
    expect (httpMac.has_value() && downloadUrlFor (*httpMac, Platform::mac) == notesUrl, "macOS with an http URL: notesUrl");

    auto noWindows = full;
    noWindows.downloadUrl = {};
    expect (downloadUrlFor (noWindows, Platform::windows) == notesUrl, "Windows without its URL: notesUrl");

    auto onlyInstallers = full;
    onlyInstallers.notesUrl = {};
    expect (downloadUrlFor (onlyInstallers, Platform::other).isEmpty()
            && ! noticeFor (onlyInstallers, "0.4.1", {}, Platform::other, "LufsMaxx").has_value(),
            "nothing usable for the platform: no notice");

    const auto allHttp = parseReply (replyJson ({ { "downloadUrl", "http://a.invalid/x" }, { "downloadUrlMac", "http://a.invalid/y" },
                                                  { "notesUrl", "http://a.invalid/z" } }));
    expect (allHttp.has_value() && ! noticeFor (*allHttp, "0.4.1", {}, Platform::mac, "LufsMaxx").has_value(),
            "every URL http: no notice");
}

// 5. Notice rules
void testNotices()
{
    const auto reply = newerReply();
    const auto notice = noticeFor (reply, "0.4.1", {}, Platform::other, "LufsMaxx");
    expect (notice.has_value() && notice->text == "LufsMaxx 0.10.2 is available" && notice->url == notesUrl
            && notice->version == "0.10.2" && ! notice->fromServer, "newer, not dismissed: the notice");

    expect (! noticeFor (newerReply ("0.4.1"), "0.4.1", {}, Platform::other, "LufsMaxx").has_value(), "the same version: none");
    expect (! noticeFor (newerReply ("0.4.0"), "0.4.1", {}, Platform::other, "LufsMaxx").has_value(), "an older version: none");
    expect (! noticeFor (Reply {}, "0.4.1", {}, Platform::other, "LufsMaxx").has_value(), "no release (null): none");
    expect (! noticeFor (reply, "0.4.1", "0.10.2", Platform::other, "LufsMaxx").has_value(), "dismissed 0.10.2: none");
    expect (! noticeFor (newerReply ("0.10.0"), "0.4.1", "0.10", Platform::other, "LufsMaxx").has_value(),
            "dismissed 0.10 covers 0.10.0");
    expect (noticeFor (reply, "0.4.1", "0.9.0", Platform::other, "LufsMaxx").has_value(), "an older version dismissed: the notice");
    expect (! noticeFor (reply, "unknown", {}, Platform::other, "LufsMaxx").has_value(), "this build's version not a version: none");
    expect (! noticeFor (newerReply ("999999999.999999999.999999999.999999999"), "0.4.1", {}, Platform::other, "LufsMaxx").has_value(),
            "a version longer than the notice can show (39 characters): none");
    expect (noticeFor (newerReply ("2026.12.31.12345"), "0.4.1", {}, Platform::other, "LufsMaxx").has_value() == false
                && noticeFor (newerReply ("2026.12.31.1234"), "0.4.1", {}, Platform::other, "LufsMaxx").has_value(),
            "16 characters: none; 15: the notice");

    auto withMessage = reply;
    withMessage.message = "LufsMaxx 0.10.2 is out";
    const auto fromServer = noticeFor (withMessage, "0.4.1", {}, Platform::other, "LufsMaxx");
    expect (fromServer.has_value() && fromServer->text == "LufsMaxx 0.10.2 is out" && fromServer->fromServer,
            "the server's message is the text");

    expect (notice.has_value() && displayForms (*notice, "LufsMaxx")
                == juce::StringArray { "LufsMaxx 0.10.2 is available", "0.10.2 is available", "0.10.2 available" },
            "display forms without a message: the three built forms");
    expect (fromServer.has_value() && displayForms (*fromServer, "LufsMaxx")
                == juce::StringArray { "LufsMaxx 0.10.2 is out", "LufsMaxx 0.10.2 is available", "0.10.2 is available", "0.10.2 available" },
            "display forms with a message: the message, then the built forms (from the version)");
}

// 6. The 24 h rule
void testDue()
{
    expect (isDue (0, t0), "never checked: due");
    expect (isDue (t0, t0 + day), "24 h later: due");
    expect (isDue (t0 + 1000, t0), "the clock went back: due");
    expect (! isDue (t0, t0 + day - 1), "just under 24 h: not due");
    expect (! isDue (t0, t0), "just checked: not due");
}

// 7. Endpoint and URL
void testEndpoint()
{
    expect (versionUrl ("https://store.invalid/", "prod_X") == "https://store.invalid/api/version?product=prod_X", "versionUrl");
    expect (versionUrl (" https://store.invalid ", productId) == expectedUrl, "versionUrl trims the base");
    expect (versionUrl ("https://store.invalid", "a b&c") == "https://store.invalid/api/version?product=a%20b%26c", "the ID is escaped");

    // String checks only: nothing is contacted.
    for (const auto* good : { "https://anymeans-store.selfiat-marketing.workers.dev", "http://127.0.0.1:8765", "http://localhost:8765",
                              "http://localhost", "http://127.0.0.1:8765/" })
        expect (endpointAllowed (good), juce::String ("allowed: ") + good);

    for (const auto* bad : { "http://example.com", "http://127.0.0.1.evil.invalid", "http://localhost.evil.invalid:8765", "ftp://x",
                             "", "http://", "http://user@127.0.0.1", "http://10.0.0.1:8765" })
        expect (! endpointAllowed (bad), juce::String ("refused: ") + bad);
}

// 8. Environment
void setVariable (const char* name, const char* value)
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

void testEnvironment()
{
    const auto* before = std::getenv (disableVariable);
    const std::string saved = before != nullptr ? before : "";
    const auto wasSet = before != nullptr;

    setVariable (disableVariable, nullptr);
    expect (! disabledByEnvironment(), "not set: checks on");
    setVariable (disableVariable, "1");
    expect (disabledByEnvironment(), "1: checks off");
    setVariable (disableVariable, "0");
    expect (! disabledByEnvironment(), "0: checks on");
    setVariable (disableVariable, "");
    expect (! disabledByEnvironment(), "empty: checks on");
    setVariable (disableVariable, "yes");
    expect (disabledByEnvironment(), "yes: checks off");

    setVariable (disableVariable, wasSet ? saved.c_str() : nullptr);
}

//==============================================================================
// 9. The settings file
void testSettingsFile()
{
    Fixture f;
    const Settings settings (f.file);
    using key = Settings::key;

    {
        const auto empty = settings.read();
        expect (empty.has_value() && empty->checkedAt == 0 && empty->reply == Reply {} && empty->dismissedVersion.isEmpty()
                && ! empty->checksOff, "a missing file reads as empty");
        expect (! f.file.exists(), "reading creates no file");
    }

    {
        const auto first = settings.claimCheck (t0);
        expect (first.fileRead && first.claimed && first.previousCheckedAt == 0 && f.value (key::checkedAt) == juce::String (t0),
                "the first claim records the attempt time");

        juce::MemoryBlock bytes;
        f.file.loadFileAsData (bytes);
        const auto modified = f.file.getLastModificationTime();
        juce::Thread::sleep (20);

        const auto second = settings.claimCheck (t0 + hour);
        juce::MemoryBlock after;
        f.file.loadFileAsData (after);
        expect (second.fileRead && ! second.claimed && second.stored.checkedAt == t0, "an hour later: no claim");
        expect (after == bytes && f.file.getLastModificationTime() == modified, "a claim that is not due writes nothing");

        const auto third = settings.claimCheck (t0 + day);
        expect (third.claimed && third.previousCheckedAt == t0 && f.value (key::checkedAt) == juce::String (t0 + day), "24 h later: claimed");

        expect (settings.releaseClaim (t0 + day, t0) && f.value (key::checkedAt) == juce::String (t0), "releaseClaim puts the previous time back");

        const auto fourth = settings.claimCheck (t0 + day + hour);
        expect (fourth.claimed, "claimed again");
        settings.releaseClaim (t0 + day, t0);
        expect (f.value (key::checkedAt) == juce::String (t0 + day + hour), "an old claim's release leaves a newer claim alone");
    }

    {
        f.writeRaw ({ { "someOtherSetting", "42" } });

        auto reply = newerReply();
        reply.message = "<b>New</b> build out";
        expect (settings.storeReply (reply, t0 + 5), "storeReply");
        expect (settings.storeDismissed ("v0.9.0"), "storeDismissed");

        const auto stored = settings.read();
        expect (stored.has_value() && stored->reply == reply && stored->repliedAt == t0 + 5, "the reply reads back as stored");
        expect (stored.has_value() && stored->reply.message == "<b>New</b> build out", "a message that starts with < reads back whole");
        expect (stored.has_value() && stored->dismissedVersion == "0.9.0", "the dismissed version reads back (normalised)");
        expect (f.value ("someOtherSetting") == "42", "a key written by someone else survives every write");

        auto noMessage = newerReply ("0.10.3");
        settings.storeReply (noMessage, t0 + 6);
        const auto again = settings.read();
        expect (again.has_value() && again->reply == noMessage && again->dismissedVersion == "0.9.0",
                "a new reply replaces the cache and keeps the dismissal");
    }

    {
        // A hand-edited or damaged file reads back cleaned.
        const auto long500 = juce::String::repeatedString ("b", 250) + "\n" + juce::String::repeatedString ("c", 249);
        f.writeRaw ({ { key::downloadUrl, "http://dl.example.invalid/a.exe" }, { key::latestVersion, "x" },
                      { key::message, juce::Base64::toBase64 (long500) }, { key::notesUrl, "https://ok.invalid/\"x" },
                      { key::checkedAt, "-5" } });
        const auto stored = settings.read();
        expect (stored.has_value() && stored->reply.downloadUrl.isEmpty() && stored->reply.notesUrl.isEmpty(), "unsafe URLs read as empty");
        expect (stored.has_value() && stored->reply.latestVersion.isEmpty(), "a version that is not a version reads as empty");
        expect (stored.has_value() && stored->reply.message.length() == maxMessageLength && ! stored->reply.message.containsChar ('\n'),
                "a stored message is cleaned again");
        expect (stored.has_value() && stored->checkedAt == 0, "a negative time reads as 0");

        f.writeRaw ({ { key::message, "%%% not base64 %%%" } });
        const auto notBase64 = settings.read();
        expect (notBase64.has_value() && notBase64->reply.message.isEmpty(), "a message that is not Base64 reads as empty");
    }

    {
        f.writeRaw ({ { key::updateCheck, "0" } });
        expect (settings.read()->checksOff, "updateCheck = 0: checks off");
        const auto claim = settings.claimCheck (t0 + 10 * day);
        expect (claim.fileRead && ! claim.claimed, "and no claim");
        f.writeRaw ({ { key::updateCheck, "1" } });
        expect (! settings.read()->checksOff, "updateCheck = 1: checks on");
    }

    {
        f.file.replaceWithText (juce::String::repeatedString ("<!-- damaged -->", 5000));
        expect (f.file.getSize() > Settings::maxFileBytes, "a file over 64 kB");
        const auto stored = settings.read();
        expect (stored.has_value() && stored->checkedAt == 0, "reads as empty");
        expect (! f.file.exists() || f.file.getSize() < Settings::maxFileBytes, "and is replaced");
    }

    {
        const auto blocker = f.folder.getChildFile ("blocked");
        blocker.replaceWithText ("a file where a folder should be");
        const Settings underFile (blocker.getChildFile ("LufsMaxx").getChildFile ("Settings.xml"));
        const auto claim = underFile.claimCheck (t0);
        expect (claim.fileRead && ! claim.claimed, "a path whose parent is a file: no claim, nothing thrown");
        expect (! underFile.storeDismissed ("0.10.2"), "and no write");

        const auto folderPath = f.folder.getChildFile ("isFolder.xml");
        folderPath.createDirectory();
        const Settings isFolder (folderPath);
        expect (! isFolder.read().has_value(), "a path that is a folder: read gives nothing");
        expect (! isFolder.claimCheck (t0).fileRead, "and claimCheck reads nothing");
    }
}

//==============================================================================
// 10 to 13. The checker: first open, cache, once a day, one run at a time
void testCheckerBasics()
{
    Fixture f;
    using key = Settings::key;
    Counter counter;

    {
        auto checker = f.make();
        checker->addListener (&counter);
        expect (Fixture::run (*checker), "the first run ends");

        const auto urls = f.store.urls();
        expect (f.store.gets == 1 && urls.size() == 1 && urls.front() == expectedUrl, "one GET, to exactly " + juce::String (expectedUrl));
        expect (urls.size() == 1 && ! urls.front().contains ("key") && ! urls.front().contains ("machine"), "no key or machine ID in the request");
        expect (f.store.posts == 0, "no POST");
        expect (counter.calls == 1, "the listener is told once");
        expect (checker->getNotice().has_value() && checker->getNotice()->text == "LufsMaxx 0.10.2 is available"
                && checker->getNotice()->url == notesUrl, "the notice, with the product page on this platform");
        expect (f.value (key::checkedAt) == juce::String (t0) && f.value (key::latestVersion) == "0.10.2"
                && f.value (key::notesUrl) == notesUrl && f.value (key::downloadUrlMac) == macUrl,
                "the file holds the attempt time and the cached reply");
        checker->removeListener (&counter);
    }

    {
        f.clock = t0 + hour;
        auto second = f.make();
        expect (Fixture::run (*second) && f.store.gets == 1, "a second checker within 24 h makes no GET");
        expect (second->getNotice().has_value() && second->getNotice()->version == "0.10.2", "and shows the cached notice");

        f.clock = t0 + day;
        expect (Fixture::run (*second) && f.store.gets == 2, "24 h later: one more GET");

        f.clock = t0 + 2 * day;
        second->editorOpened();
        second->editorOpened();
        second->editorOpened();
        expect (pumpUntil ([&] { return ! second->isBusy(); }) && f.store.gets == 3, "three opens at once: one GET");
    }
}

// 14. Failures
void testFailures()
{
    Fixture f;
    using key = Settings::key;

    const std::pair<const char*, std::function<HttpResponse (const juce::String&)>> cases[] = {
        { "not reached", [] (const juce::String&) { return HttpResponse {}; } },
        { "HTTP 500", [] (const juce::String&) { return HttpResponse { true, 500, replyJson() }; } },
        { "bad JSON", [] (const juce::String&) { return ok ("{this is not json"); } },
        { "ok false", [] (const juce::String&) { return ok (R"({"ok":false,"error":"Unknown product"})"); } },
        { "latestVersion null", [] (const juce::String&) { return ok (replyJson ({ { "latestVersion", juce::var() } })); } },
        { "over-size body", [] (const juce::String&) { return ok (replyJson ({ { "padding", juce::String::repeatedString ("x", 20000) } })); } },
    };

    for (const auto& [name, respond] : cases)
    {
        f.fresh();
        f.store.respond = respond;
        const juce::String what (name);

        {
            auto checker = f.make();
            expect (Fixture::run (*checker) && f.store.gets == 1, what + ": one GET");
            expect (! checker->getNotice().has_value(), what + ": no notice");
            expect (f.value (key::checkedAt) == juce::String (t0), what + ": the attempt is recorded");
        }

        f.clock = t0 + hour;
        auto again = f.make();
        expect (Fixture::run (*again) && f.store.gets == 1, what + ": no retry within 24 h");
    }

    // A cached newer reply survives a failed check; a "no release" reply clears it.
    f.fresh();
    {
        auto checker = f.make();
        Fixture::run (*checker);
        expect (checker->getNotice().has_value(), "a newer version cached and shown");

        f.clock = t0 + day;
        f.store.respond = [] (const juce::String&) { return HttpResponse {}; };
        expect (Fixture::run (*checker) && f.store.gets == 2 && checker->getNotice().has_value()
                && f.value (key::latestVersion) == "0.10.2", "offline the next day: the cached notice stays");

        f.clock = t0 + 2 * day;
        f.store.respond = [] (const juce::String&) { return ok ("{bad"); };
        expect (Fixture::run (*checker) && checker->getNotice().has_value(), "a bad reply: the cached notice stays");

        f.clock = t0 + 3 * day;
        f.store.respond = [] (const juce::String&) { return ok (replyJson ({ { "latestVersion", juce::var() } })); };
        expect (Fixture::run (*checker) && ! checker->getNotice().has_value() && f.value (key::latestVersion).isEmpty(),
                "latestVersion null: the cache is cleared and the notice goes");
    }
}

// 15. Dismiss
void testDismiss()
{
    Fixture f;
    Counter counter;

    {
        auto checker = f.make();
        Fixture::run (*checker);
        checker->addListener (&counter);
        expect (checker->getNotice().has_value(), "the notice shows");

        checker->dismiss ("0.10.2");
        expect (! checker->getNotice().has_value() && counter.calls == 1, "dismissed: gone at once, the listener told");
        expect (pumpUntil ([&] { return ! checker->isWritingDismissal(); }), "the dismissal is written on its own thread");
        expect (f.value (Settings::key::dismissedVersion) == "0.10.2", "the file holds the dismissed version");
        checker->removeListener (&counter);
    }

    {
        f.clock = t0 + hour;
        auto next = f.make();
        Fixture::run (*next);
        expect (! next->getNotice().has_value(), "a new checker shows nothing for 0.10.2");

        f.clock = t0 + day;
        f.store.respond = [] (const juce::String&) { return ok (replyJson ({ { "latestVersion", "0.10.3" } })); };
        Fixture::run (*next);
        expect (next->getNotice().has_value() && next->getNotice()->version == "0.10.3", "0.10.3 the next day: the notice again");
    }
}

// 16. Disabled
void testDisabled()
{
    Fixture f;
    auto config = f.config();
    config.enabled = false;
    Checker checker (config);

    checker.editorOpened();
    expect (! checker.isBusy(), "disabled: editorOpened() schedules nothing");
    pumpUntil ([] { return false; }, 100);
    expect (f.store.gets == 0 && f.store.transports == 0 && ! f.file.exists() && ! checker.getNotice().has_value(),
            "no transport, no GET, no file");
}

// 17. Watchdog
void testWatchdog()
{
    Fixture f;
    f.store.mode = Store::Mode::ignoreTimeout;
    auto checker = f.make();

    const auto start = juce::Time::getMillisecondCounter();
    checker->editorOpened();
    const auto ended = pumpUntil ([&] { return ! checker->isBusy(); }, 8000);
    const auto took = juce::Time::getMillisecondCounter() - start;

    expect (ended && f.store.cancels == 1 && took < 4000, "a request that ignores its time-out is cancelled by the watchdog ("
                                                          + juce::String (took) + " ms)");
    expect (f.value (Settings::key::checkedAt) == juce::String (t0) && ! checker->getNotice().has_value(),
            "the attempt stays recorded; no notice");
}

// 18. Destroy while busy (the plug-in being unloaded)
void testDestroyWhileBusy()
{
    Fixture f;
    Counter counter;
    using key = Settings::key;

    {
        f.store.mode = Store::Mode::blockUntilCancelled;
        auto checker = f.make();
        checker->addListener (&counter);
        checker->editorOpened();
        expect (pumpUntil ([&] { return f.store.getStarted.load(); }), "the GET has started");

        const auto start = juce::Time::getMillisecondCounter();
        checker.reset();
        expect (juce::Time::getMillisecondCounter() - start < 2000, "destroying during a request does not hang");
        expect (f.store.cancels == 1, "the request was cancelled");
        pumpUntil ([] { return false; }, 300);
        expect (counter.calls == 0, "no listener call afterwards");
        expect (f.value (key::checkedAt) == juce::String (t0), "the request went out: the attempt stays recorded");

        f.clock = t0 + hour;
        f.store.mode = Store::Mode::answer;
        auto next = f.make();
        expect (Fixture::run (*next) && f.store.gets == 1, "so the next checker makes no request the same day");
    }

    {
        // Destroyed during the start delay: nothing sent, nothing recorded.
        f.fresh();
        auto config = f.config();
        config.startDelayMs = 200;
        auto checker = std::make_unique<Checker> (config);
        checker->editorOpened();
        checker.reset();
        pumpUntil ([] { return false; }, 400);
        expect (f.store.transports == 0 && f.store.gets == 0 && ! f.file.exists(), "destroyed during the start delay: no request, no record");
    }

    {
        // Destroyed after the claim, before the request: the claim is given back. The test's
        // deliver holds the run at its first report (between the claim and the GET) for 300 ms.
        f.fresh();
        juce::WaitableEvent reached, go;
        auto config = f.config();
        config.deliver = [&reached, &go] (std::function<void()> report)
        {
            reached.signal();
            go.wait (300);
            juce::MessageManager::callAsync (std::move (report));
        };

        auto checker = std::make_unique<Checker> (config);
        checker->editorOpened();
        expect (pumpUntil ([&] { return reached.wait (0); }), "the run has made its claim");
        checker.reset();
        expect (f.store.gets == 0 && f.value (key::checkedAt).isEmpty(), "destroyed before the request: no request, the claim given back");
    }

    {
        // A transport that ignores cancel() and answers late: the destructor waits for it.
        f.fresh();
        f.store.answerDelayMs = 300;
        auto checker = f.make();
        checker->addListener (&counter);
        checker->editorOpened();
        expect (pumpUntil ([&] { return f.store.getStarted.load(); }), "the GET has started");
        checker.reset();
        pumpUntil ([] { return false; }, 300);
        expect (counter.calls == 0, "a late answer never reaches a destroyed checker");
    }
}

// 18b. The last editor closes
void testEditorClosed()
{
    Fixture f;
    using key = Settings::key;

    {
        // During the start delay: the run never starts.
        auto config = f.config();
        config.startDelayMs = 200;
        Checker checker (config);
        checker.editorOpened();
        checker.editorOpened();
        checker.editorClosed();
        expect (checker.isBusy(), "one of two editors closed: the run is still scheduled");
        checker.editorClosed();
        expect (! checker.isBusy(), "the last one closed during the start delay: nothing scheduled");
        pumpUntil ([] { return false; }, 400);
        expect (f.store.transports == 0 && f.store.gets == 0 && ! f.file.exists(), "no request, no record");
    }

    {
        // After the claim, before the request: no request, the claim given back; an editor that
        // opens before the run ends gets a run of its own.
        f.fresh();
        juce::WaitableEvent reached, go;
        std::atomic<int> reports { 0 };
        auto config = f.config();
        config.deliver = [&] (std::function<void()> report)
        {
            if (reports++ == 0)
            {
                reached.signal();
                go.wait (5000);
            }

            juce::MessageManager::callAsync (std::move (report));
        };

        Checker checker (config);
        checker.editorOpened();
        expect (pumpUntil ([&] { return reached.wait (0); }), "the run has made its claim");

        const auto start = juce::Time::getMillisecondCounter();
        checker.editorClosed();
        expect (juce::Time::getMillisecondCounter() - start < 100, "closing the last editor does not wait");

        go.signal();
        expect (pumpUntil ([&] { return ! checker.isBusy(); }) && f.store.gets == 0 && f.value (key::checkedAt).isEmpty(),
                "closed before the request: none sent, the claim given back");

        reports = 0;
        reached.reset();
        go.reset();
        checker.editorOpened();
        expect (pumpUntil ([&] { return reached.wait (0); }), "the next open claims again");
        checker.editorClosed();
        checker.editorOpened();   // back before the stopped run has ended
        go.signal();
        expect (pumpUntil ([&] { return ! checker.isBusy() && f.store.gets == 1; }), "an editor open again when the run stops: it checks after all");
        expect (checker.getNotice().has_value() && f.value (key::checkedAt) == juce::String (t0), "and shows the notice");
    }

    {
        // After the request went out: it runs on in the background, nothing waits, the reply is cached.
        f.fresh();
        f.store.mode = Store::Mode::blockUntilReleased;
        auto checker = f.make();
        checker->editorOpened();
        expect (pumpUntil ([&] { return f.store.getStarted.load(); }), "the GET has started");

        const auto start = juce::Time::getMillisecondCounter();
        checker->editorClosed();
        expect (juce::Time::getMillisecondCounter() - start < 100 && checker->isBusy() && f.store.cancels == 0,
                "closing the last editor during the request: no wait, the request runs on");

        f.store.released.signal();
        expect (pumpUntil ([&] { return ! checker->isBusy(); }), "the run ends");
        expect (f.store.gets == 1 && f.value (key::checkedAt) == juce::String (t0) && f.value (key::latestVersion) == "0.10.2",
                "the attempt is recorded and the reply cached");
        expect (checker->getNotice().has_value(), "the next editor shows the notice at once");
    }
}

// 18c. A cached notice shows before the day's request returns
void testCachedWhileChecking()
{
    Fixture f;
    Settings (f.file).storeReply (newerReply(), t0 - 2 * day);
    f.writeRaw ({ { Settings::key::checkedAt, juce::String (t0 - 2 * day) } });
    f.store.mode = Store::Mode::blockUntilReleased;

    auto checker = f.make();
    checker->editorOpened();
    expect (pumpUntil ([&] { return f.store.getStarted.load(); }), "a check is due: the GET waits");
    expect (pumpUntil ([&] { return checker->getNotice().has_value(); }) && checker->isBusy(),
            "the cached notice shows while the request is still running");

    f.store.released.signal();
    expect (pumpUntil ([&] { return ! checker->isBusy(); }) && checker->getNotice().has_value(), "and stays after the reply");
}

// 19. Unwritable settings
void testUnwritable()
{
    Fixture f;
    f.folder.createDirectory();
    f.folder.getChildFile ("Anymeans").replaceWithText ("a file where a folder should be");

    auto checker = f.make();
    expect (Fixture::run (*checker) && f.store.gets == 0 && ! checker->getNotice().has_value(),
            "settings that cannot be written: no record, no request, no notice");
}

// 20. A file that cannot be read keeps the notice
void testUnreadable()
{
    Fixture f;
    Counter counter;
    auto checker = f.make();
    Fixture::run (*checker);
    expect (checker->getNotice().has_value(), "the notice shows");
    checker->addListener (&counter);

    // Root can read any file, so permissions cannot make it unreadable here: a folder in its place.
    f.file.deleteFile();
    f.file.createDirectory();
    f.clock = t0 + day;

    expect (Fixture::run (*checker) && f.store.gets == 1, "no GET when the file cannot be read");
    expect (checker->getNotice().has_value() && counter.calls == 0, "the notice stays, no listener call");
    checker->removeListener (&counter);
}

// 21. Dismiss during a run
void testDismissDuringRun()
{
    Fixture f;
    auto checker = f.make();
    Fixture::run (*checker);
    expect (checker->getNotice().has_value(), "a cached newer version shows");

    f.clock = t0 + day;
    f.store.mode = Store::Mode::blockUntilReleased;
    f.store.getStarted = false;
    checker->editorOpened();
    expect (pumpUntil ([&] { return f.store.getStarted.load(); }), "the GET waits");

    checker->dismiss ("0.10.2");
    expect (! checker->getNotice().has_value(), "dismissed while the GET waits");

    f.store.released.signal();
    expect (pumpUntil ([&] { return ! checker->isBusy() && ! checker->isWritingDismissal(); }), "the run ends");
    expect (! checker->getNotice().has_value(), "the notice stays hidden");
    expect (f.value (Settings::key::dismissedVersion) == "0.10.2" && f.value (Settings::key::repliedAt) == juce::String (t0 + day),
            "the file holds the dismissal and the new reply");
}

// 22. Two checkers on one file
void testTwoCheckers()
{
    Fixture f;
    auto a = f.make();
    auto b = f.make();

    a->editorOpened();
    b->editorOpened();
    expect (pumpUntil ([&] { return ! a->isBusy() && ! b->isBusy(); }), "both runs end");
    expect (f.store.gets == 1, "two checkers started together: one GET");

    auto& other = a->getNotice().has_value() ? *b : *a;
    Fixture::run (other);
    expect (a->getNotice().has_value() && b->getNotice().has_value(), "the other one shows the cached notice at its next open");
}

// 23. No transport
void testNoTransport()
{
    Fixture f;
    Settings (f.file).storeReply (newerReply(), t0 - hour);

    for (const auto empty : { true, false })
    {
        auto config = f.config();
        config.makeTransport = empty ? std::function<std::unique_ptr<activation::HttpTransport>()>()
                                     : [] { return std::unique_ptr<activation::HttpTransport>(); };
        Checker checker (config);
        const juce::String what (empty ? "no makeTransport" : "makeTransport gives nothing");

        expect (Fixture::run (checker) && ! checker.isBusy(), what + ": the run ends");
        expect (f.value (Settings::key::checkedAt).isEmpty(), what + ": no claim written");
        expect (checker.getNotice().has_value(), what + ": the cached reply is shown");
    }
}

// 24. The user's off switch
void testUserOffSwitch()
{
    Fixture f;
    Settings (f.file).storeReply (newerReply(), t0 - hour);
    f.writeRaw ({ { Settings::key::updateCheck, "0" } });

    auto checker = f.make();
    expect (Fixture::run (*checker) && f.store.gets == 0 && ! checker->getNotice().has_value(),
            "updateCheck = 0: no GET, no notice (even with a cached newer reply)");
}
} // namespace

//==============================================================================
int main()
{
    const juce::ScopedJuceInitialiser_GUI messageThread;

    const std::pair<const char*, void (*)()> tests[] = {
        { "versions", testVersions },
        { "replies", testReplies },
        { "URLs", testUrls },
        { "download per platform", testDownloadUrls },
        { "notice rules", testNotices },
        { "24 h rule", testDue },
        { "endpoint", testEndpoint },
        { "environment", testEnvironment },
        { "settings file", testSettingsFile },
        { "checker: first open, cache, daily, one run", testCheckerBasics },
        { "checker: failures", testFailures },
        { "checker: dismiss", testDismiss },
        { "checker: disabled", testDisabled },
        { "checker: watchdog", testWatchdog },
        { "checker: destroy while busy", testDestroyWhileBusy },
        { "checker: the last editor closes", testEditorClosed },
        { "checker: cached notice while checking", testCachedWhileChecking },
        { "checker: unwritable settings", testUnwritable },
        { "checker: unreadable settings keep the notice", testUnreadable },
        { "checker: dismiss during a run", testDismissDuringRun },
        { "checker: two checkers, one file", testTwoCheckers },
        { "checker: no transport", testNoTransport },
        { "checker: the user's off switch", testUserOffSwitch },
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
