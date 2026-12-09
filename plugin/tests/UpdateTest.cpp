// Tests for the update check: the rules, the user settings file and the checker, with a fake
// store (its own transport), temporary user settings files and a fake clock. Nothing here touches
// the network.

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <vector>

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

#if JUCE_LINUX || JUCE_BSD
 #include <unistd.h>
#endif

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
    int calls = 0, switchCalls = 0;
    void updateNoticeChanged() override   { ++calls; }
    void updateSwitchChanged() override   { ++switchCalls; }
};

/** Holds a run or the writer at a Checker::Pause until opened (Config::pauseForTests). Open
    every point before a checker that uses it is destroyed. */
struct Gate
{
    struct Point
    {
        std::atomic<bool> hold { false };
        juce::WaitableEvent reached { true }, go { true };   // manual reset

        void pass()
        {
            if (! hold)
                return;

            reached.signal();
            go.wait (10000);
        }

        void close()        { go.reset(); reached.reset(); hold = true; }
        void open()         { hold = false; go.signal(); }
        bool isReached()    { return reached.wait (0); }
    };

    Point jobStart, beforeRequest, writer;

    std::function<void (Checker::Pause)> function()
    {
        return [this] (Checker::Pause p)
        {
            (p == Checker::Pause::jobStart ? jobStart : p == Checker::Pause::beforeRequest ? beforeRequest : writer).pass();
        };
    }

    void openAll()   { jobStart.open(); beforeRequest.open(); writer.open(); }
    ~Gate()          { openAll(); }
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

    /** A fresh start: no user settings file, the store's counters back to 0, the clock at t0. */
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

    const auto exact = juce::String::repeatedString ("a", maxMessageLength);
    expect (messageOf (exact) == exact, "a message of exactly 300 characters is kept whole (the hover help shows it all)");
    const auto longMessage = messageOf (juce::String::repeatedString ("a", 500));
    expect (longMessage.length() == maxMessageLength && longMessage.endsWith (ellipsis), "a 500-character message is cut to 300 with an ellipsis");
    const auto words = messageOf (juce::String::repeatedString ("abcdefgh ", 40));   // 359 characters; the 300th is inside a word
    expect (words.length() == 33 * 9 && words.endsWith ("abcdefgh" + ellipsis),
            "a long message of words is cut before the word that does not fit: \"" + words + "\"");
    const auto sentences = messageOf (juce::String::repeatedString ("One two three. ", 20) + "Please update.");
    expect (sentences.endsWith ("three" + ellipsis) && ! sentences.contains ("Please") && sentences.length() <= maxMessageLength,
            "a cut after a whole sentence still shows an ellipsis (no dot before it): \"" + sentences.getLastCharacters (20) + "\"");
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

// 4. Download per platform: only the installer for this platform, never the product page
void testDownloadUrls()
{
    const auto full = newerReply();
    expect (downloadUrlFor (full, Platform::mac) == macUrl, "macOS + both links: downloadUrlMac");
    expect (downloadUrlFor (full, Platform::windows) == windowsUrl, "Windows + both links: downloadUrl");
    expect (downloadUrlFor (full, Platform::other) == macUrl, "other (Linux) + both links: downloadUrlMac");

    auto noMac = full;
    noMac.downloadUrlMac = {};
    expect (downloadUrlFor (noMac, Platform::mac).isEmpty(), "macOS + only downloadUrl: empty (no notesUrl fallback)");
    expect (downloadUrlFor (noMac, Platform::other).isEmpty(), "other + only downloadUrl: empty");

    auto noWindows = full;
    noWindows.downloadUrl = {};
    expect (downloadUrlFor (noWindows, Platform::windows).isEmpty(), "Windows + only downloadUrlMac: empty");

    auto onlyNotes = full;
    onlyNotes.downloadUrl = {};
    onlyNotes.downloadUrlMac = {};

    for (const auto platform : { Platform::mac, Platform::windows, Platform::other })
        expect (downloadUrlFor (onlyNotes, platform).isEmpty(), "only notesUrl: empty on every platform");

    const auto httpMac = parseReply (replyJson ({ { "downloadUrlMac", "http://dl.example.invalid/a.pkg" } }));
    expect (httpMac.has_value() && downloadUrlFor (*httpMac, Platform::mac).isEmpty(), "an unsafe http:// Mac link (through parseReply): empty");

    const auto nullMac = parseReply (replyJson ({ { "downloadUrlMac", juce::var() } }));
    expect (nullMac.has_value() && downloadUrlFor (*nullMac, Platform::mac).isEmpty()
                && downloadUrlFor (*nullMac, Platform::windows) == windowsUrl,
            "a null Mac link: empty on macOS, the Windows link on Windows");
}

// 5. Notice rules
void testNotices()
{
    const juce::StringArray none;
    const auto reply = newerReply();
    const auto notice = noticeFor (reply, "0.4.1", none, Platform::other, "LufsMaxx");
    expect (notice.has_value() && notice->text == "LufsMaxx 0.10.2 is available" && notice->url == macUrl
            && notice->version == "0.10.2" && ! notice->fromServer, "newer, not dismissed: the notice (Linux: the Mac link)");
    expect (builtText ("LufsMaxx", "0.10.2") == "LufsMaxx 0.10.2 is available", "the built text");

    expect (! noticeFor (newerReply ("0.4.1"), "0.4.1", none, Platform::other, "LufsMaxx").has_value(), "the same version: none");
    expect (! noticeFor (newerReply ("0.4.0"), "0.4.1", none, Platform::other, "LufsMaxx").has_value(), "an older version: none");
    expect (! noticeFor (Reply {}, "0.4.1", none, Platform::other, "LufsMaxx").has_value(), "no release (null): none");
    expect (! noticeFor (reply, "0.4.1", juce::StringArray { "0.10.2" }, Platform::other, "LufsMaxx").has_value(), "dismissed 0.10.2: none");
    expect (! noticeFor (newerReply ("0.10.0"), "0.4.1", juce::StringArray { "0.10" }, Platform::other, "LufsMaxx").has_value(),
            "dismissed 0.10 covers 0.10.0");
    expect (noticeFor (reply, "0.4.1", juce::StringArray { "0.9.0" }, Platform::other, "LufsMaxx").has_value(), "an older version dismissed: the notice");
    expect (! noticeFor (reply, "unknown", none, Platform::other, "LufsMaxx").has_value(), "this build's version not a version: none");

    // No installer for the platform: still a notice, without a Download link.
    auto onlyNotes = reply;
    onlyNotes.downloadUrl = {};
    onlyNotes.downloadUrlMac = {};

    for (const auto platform : { Platform::mac, Platform::windows, Platform::other })
    {
        const auto n = noticeFor (onlyNotes, "0.4.1", none, platform, "LufsMaxx");
        expect (n.has_value() && n->url.isEmpty(), "no installer links: the notice, with an empty url");
    }

    auto noMac = reply;
    noMac.downloadUrlMac = {};
    const auto macNotice = noticeFor (noMac, "0.4.1", none, Platform::mac, "LufsMaxx");
    const auto windowsNotice = noticeFor (noMac, "0.4.1", none, Platform::windows, "LufsMaxx");
    expect (macNotice.has_value() && macNotice->url.isEmpty() && windowsNotice.has_value() && windowsNotice->url == windowsUrl,
            "no Mac link: macOS without Download, Windows with");

    // Any version length gives a notice (owner rule 4: newer and not dismissed); NoticeBar fits it.
    expect (noticeFor (newerReply ("10.10.10.1"), "0.4.1", none, Platform::other, "LufsMaxx").has_value(),
            "no message, a 10-character version: the notice");
    const auto eleven = noticeFor (newerReply ("10.10.10.10"), "0.4.1", none, Platform::other, "LufsMaxx");
    expect (eleven.has_value() && eleven->text == "LufsMaxx 10.10.10.10 is available" && ! eleven->fromServer,
            "no message, an 11-character version: the notice, with the built sentence");
    expect (noticeFor (newerReply ("999999999.999999999.999999999.999999999"), "0.4.1", none, Platform::other, "LufsMaxx").has_value(),
            "no message, a 39-character version: the notice");

    auto longVersion = newerReply ("10.10.10.10");
    longVersion.message = "A new LufsMaxx is out";
    const auto withLong = noticeFor (longVersion, "0.4.1", none, Platform::other, "LufsMaxx");
    expect (withLong.has_value() && withLong->text == "A new LufsMaxx is out" && withLong->fromServer && withLong->version == "10.10.10.10",
            "with a message, an 11-character version: the notice, whose text is the message");

    auto withMessage = reply;
    withMessage.message = "LufsMaxx 0.10.2 is out";
    const auto fromServer = noticeFor (withMessage, "0.4.1", none, Platform::other, "LufsMaxx");
    expect (fromServer.has_value() && fromServer->text == "LufsMaxx 0.10.2 is out" && fromServer->fromServer,
            "the server's message is the text");
}

// 5b. Cutting a message at a word end
void testCutAtWord()
{
    const auto atMost = [] (int n) { return [n] (const juce::String& line) { return line.length() <= n; }; };
    const juce::String message ("LufsMaxx 0.10.2 adds a fifth mode, faster release");

    const auto cut = cutAtWord (message, atMost (26));
    expect (cut == "LufsMaxx 0.10.2 adds" + ellipsis, "26 characters: never ends on the one-letter word \"a\": \"" + cut + "\"");
    expect (cutAtWord ("A new build is out", atMost (3)) == "A" + ellipsis, "a one-letter first word is kept (nothing shorter)");
    expect (cutAtWord ("Version 2 is out now", atMost (12)) == "Version 2" + ellipsis, "a one-digit word is kept (only letters step back)");

    const auto afterComma = cutAtWord (message, atMost (35));
    expect (afterComma == "LufsMaxx 0.10.2 adds a fifth mode" + ellipsis && ! afterComma.contains ("," + ellipsis),
            "a cut after \"mode,\" drops the comma: \"" + afterComma + "\"");

    for (const auto* punctuation : { ";", ":", ".", "-", " -" })
    {
        const auto line = cutAtWord (juce::String ("Out now") + punctuation + " grab it today", atMost (9));
        expect (line == "Out now" + ellipsis, juce::String ("trailing \"") + punctuation + "\" dropped before the ellipsis: \"" + line + "\"");
    }

    expect (cutAtWord (juce::String::repeatedString ("x", 40), atMost (20)).isEmpty(), "one 40-character word, 20 allowed: empty");
    expect (cutAtWord (juce::String::repeatedString ("x", 40) + " more", atMost (20)).isEmpty(), "a first word that does not fit: empty");

    const auto longest = cutAtWord ("one two three four", atMost (100));
    expect (longest == "one two three" + ellipsis, "the longest start that fits, never the whole text (the caller keeps a text that fits)");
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
    for (const auto* good : { "https://store.anymeansaudio.com", "http://127.0.0.1:8765", "http://localhost:8765",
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
// 9. The user settings file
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
        expect (settings.storeDismissed (juce::StringArray { "v0.9.0" }), "storeDismissed");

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
        expect (stored.has_value() && stored->reply.message.length() <= maxMessageLength && stored->reply.message.endsWith (ellipsis)
                    && ! stored->reply.message.containsChar ('\n'),
                "a stored message is cleaned again (cut to 300 at most, with an ellipsis)");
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
        expect (! underFile.storeDismissed (juce::StringArray { "0.10.2" }), "and no write");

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
                && checker->getNotice()->url == macUrl, "the notice, with the Mac installer (Linux follows the Mac link)");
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
        { "HTTP 201 with a good body", [] (const juce::String&) { return HttpResponse { true, 201, replyJson() }; } },
        { "HTTP 204", [] (const juce::String&) { return HttpResponse { true, 204, replyJson() }; } },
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
        expect (pumpUntil ([&] { return ! checker->isWriting(); }), "the dismissal is written on its own thread");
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

    expect (ended && f.store.cancels == 1 && took >= 200 && took < 1500,
            "a request that ignores its time-out is cancelled by the watchdog at its time-out (200 ms here; took "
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
    expect (pumpUntil ([&] { return ! checker->isBusy() && ! checker->isWriting(); }), "the run ends");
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

// 24. The user's off switch, as the file says it
void testUserOffSwitch()
{
    Fixture f;
    Settings (f.file).storeReply (newerReply(), t0 - hour);

    expect (! Settings (f.file).read()->checksOff, "updateCheck absent: on");

    for (const auto* on : { "1", "yes", " 1 ", "" })
    {
        f.writeRaw ({ { Settings::key::updateCheck, on } });
        expect (! Settings (f.file).read()->checksOff, juce::String ("updateCheck \"") + on + "\": on");
    }

    f.writeRaw ({ { Settings::key::updateCheck, " 0 " } });
    expect (Settings (f.file).read()->checksOff, "updateCheck \" 0 \": off");
    f.writeRaw ({ { Settings::key::updateCheck, "0" } });

    auto checker = f.make();
    expect (Fixture::run (*checker) && f.store.gets == 0 && ! checker->getNotice().has_value(),
            "updateCheck = 0: no GET, no notice (even with a cached newer reply)");
    expect (! checker->isCheckOn(), "and the switch shows off");
}

// 25. The "Check for updates" switch
void testSwitch()
{
    using key = Settings::key;
    const auto wait = [] (int ms) { pumpUntil ([] { return false; }, ms); };
    const auto idle = [] (Checker& c) { return pumpUntil ([&c] { return ! c.isBusy() && ! c.isWriting(); }); };
    const auto saved = [] (Checker& c) { return pumpUntil ([&c] { return c.isSwitchSaved() && ! c.isWriting(); }); };

    {
        // 1, 2. Off inside the start delay: no request; open again while off: the run only reads.
        Fixture f;
        auto config = f.config();
        config.startDelayMs = 50;
        Checker checker (config);
        checker.editorOpened();
        checker.setCheckOn (false);
        wait (150);
        expect (f.store.gets == 0 && f.store.transports == 0 && ! checker.isBusy(), "1: off inside the start delay: no request");
        expect (idle (checker) && f.value (key::updateCheck) == "0", "1: the file holds updateCheck=\"0\"");

        checker.editorClosed();
        checker.editorOpened();
        expect (idle (checker) && f.store.transports == 0 && f.store.gets == 0, "2: opened again while off: no transport, no request");
        expect (! checker.isCheckOn(), "2: still off");
    }

    {
        // 3. The claim uses this process's choice before the file holds it.
        Fixture f;
        Gate gate;
        f.writeRaw ({ { key::updateCheck, "0" } });
        auto config = f.config();
        config.pauseForTests = gate.function();
        Checker checker (config);
        expect (Fixture::run (checker) && ! checker.isCheckOn() && f.store.gets == 0, "3: the file says off: off, no request");

        gate.writer.close();
        checker.setCheckOn (true);
        expect (pumpUntil ([&] { return f.store.gets == 1 && ! checker.isBusy(); }), "3: on with an editor open: 1 request");
        expect (f.value (key::updateCheck) == "0", "3: the writer held: the file still says \"0\" (the claim used this process's choice)");
        gate.writer.open();
        expect (saved (checker) && f.value (key::updateCheck) == "1", "3: the writer released: the file says \"1\"");
    }

    {
        // 4. claimCheck never writes updateCheck.
        Fixture f;
        f.writeRaw ({ { key::updateCheck, "0" } });
        const Settings settings (f.file);
        const auto on = settings.claimCheck (t0, true);
        expect (on.claimed && f.value (key::updateCheck) == "0", "4: claimCheck (now, true) on \"0\": claims, the file still says \"0\"");

        f.fresh();
        const auto off = settings.claimCheck (t0, false);
        juce::PropertiesFile::Options options;
        options.millisecondsBeforeSaving = -1;
        const auto hasKey = f.file.existsAsFile() && juce::PropertiesFile (f.file, options).containsKey (key::updateCheck);
        expect (off.fileRead && ! off.claimed && ! hasKey, "4: claimCheck (now, false) without the key: no claim, no key added");
    }

    {
        // 5. Off while a run waits before its claim.
        Fixture f;
        Gate gate;
        f.writeRaw ({ { key::updateCheck, "0" } });
        auto config = f.config();
        config.pauseForTests = gate.function();
        Checker checker (config);
        Fixture::run (checker);
        f.store.reset();

        gate.writer.close();
        gate.jobStart.close();
        checker.setCheckOn (true);
        expect (pumpUntil ([&] { return gate.jobStart.isReached(); }), "5: the run waits at its start");
        checker.setCheckOn (false);
        gate.openAll();
        expect (idle (checker) && f.store.gets == 0, "5: off before the claim: no request");
        expect (saved (checker) && f.value (key::updateCheck) == "0" && ! checker.isCheckOn(), "5: the file says \"0\", the switch is off");
    }

    {
        // 6. Off after the claim: the claim is given back, no request, no new run.
        Fixture f;
        Gate gate;
        auto config = f.config();
        config.pauseForTests = gate.function();
        Checker checker (config);

        gate.beforeRequest.close();
        checker.editorOpened();
        expect (pumpUntil ([&] { return gate.beforeRequest.isReached(); }) && f.value (key::checkedAt) == juce::String (t0),
                "6: the run has claimed");
        checker.setCheckOn (false);
        gate.openAll();
        expect (idle (checker), "6: the run ends");
        wait (30);
        expect (! checker.isBusy() && f.store.gets == 0 && f.store.transports == 1 && f.value (key::checkedAt).isEmpty(),
                "6: no request, the claim given back, no new run");
    }

    {
        // 7. A run that read the file before the switch went off does not turn it back on.
        Fixture f;
        Gate gate;
        Counter counter;
        auto config = f.config();
        config.pauseForTests = gate.function();
        Checker checker (config);
        checker.addListener (&counter);

        gate.beforeRequest.close();
        checker.editorOpened();
        expect (pumpUntil ([&] { return gate.beforeRequest.isReached(); }), "7: the run has read the file (on) and claimed");
        checker.setCheckOn (false);
        expect (saved (checker) && counter.switchCalls == 1, "7: off, saved, the listener told once");
        gate.openAll();
        expect (idle (checker), "7: the run ends");
        expect (! checker.isCheckOn() && ! checker.getNotice().has_value() && counter.switchCalls == 1 && f.store.gets == 0,
                "7: still off, no notice, no further switch change, no request");
        checker.removeListener (&counter);
    }

    {
        // 8. On while a read-only run is going: a normal run follows.
        Fixture f;
        Gate gate;
        f.writeRaw ({ { key::updateCheck, "0" } });
        auto config = f.config();
        config.pauseForTests = gate.function();
        Checker checker (config);
        Fixture::run (checker);
        f.store.reset();

        gate.jobStart.close();
        checker.editorClosed();
        checker.editorOpened();
        expect (pumpUntil ([&] { return gate.jobStart.isReached(); }), "8: a read-only run (off) waits at its start");
        checker.setCheckOn (true);
        gate.openAll();
        expect (pumpUntil ([&] { return f.store.gets == 1 && ! checker.isBusy(); }) && f.store.transports == 1,
                "8: a normal run follows: 1 request");
    }

    {
        // 9. A failed switch write is tried again.
        Fixture f;
        f.folder.createDirectory();
        const auto blocker = f.folder.getChildFile ("Anymeans");
        blocker.replaceWithText ("a file where a folder should be");
        Checker checker (f.config());

        checker.setCheckOn (false);
        expect (! checker.isCheckOn(), "9: off at once");
        expect (pumpUntil ([&] { return ! checker.isWriting(); }), "9: the write ends");
        wait (30);
        expect (! checker.isSwitchSaved(), "9: the write failed: not saved");

        checker.editorOpened();
        expect (idle (checker) && f.store.gets == 0 && f.store.transports == 0, "9: an editor opens: no request");
        wait (30);

        blocker.deleteFile();
        f.file.getParentDirectory().createDirectory();
        checker.reread();
        expect (saved (checker) && f.value (key::updateCheck) == "0", "9: the folder is back: reread() writes the switch again");
        expect (idle (checker) && f.store.gets == 0, "9: still no request");
    }

    {
        // 10. Two checkers on one file follow each other through reread().
        Fixture f;
        auto a = f.make();
        auto b = f.make();
        Fixture::run (*a);
        Fixture::run (*b);
        expect (a->getNotice().has_value() && b->getNotice().has_value() && f.store.gets == 1, "10: both show the notice");

        a->setCheckOn (false);
        expect (saved (*a) && ! a->getNotice().has_value(), "10: A off: its notice goes");
        b->reread();
        expect (idle (*b) && ! b->isCheckOn() && ! b->getNotice().has_value(), "10: B rereads: off, its notice gone");

        b->setCheckOn (true);
        expect (saved (*b), "10: B on, saved");
        a->reread();
        expect (idle (*a) && a->isCheckOn() && a->getNotice().has_value(), "10: A rereads: on, the notice back");
        expect (f.store.gets == 1, "10: still one request (not due)");
    }

    {
        // 11. Another process turns the check back on: a closed checker sees it at its next open.
        Fixture f;
        auto a = f.make();
        auto b = f.make();
        a->setCheckOn (false);
        expect (saved (*a), "11: A off, saved");
        b->reread();
        expect (idle (*b) && ! b->isCheckOn(), "11: B rereads: off");

        a->setCheckOn (true);
        expect (saved (*a) && f.store.gets == 0, "11: A on (no editor: no run), saved");

        b->editorOpened();
        expect (pumpUntil ([&] { return f.store.gets == 1 && ! b->isBusy(); }), "11: B's open: a read-only run finds on, a normal run follows: 1 request");
        expect (b->isCheckOn() && f.store.transports == 1, "11: B is on; one transport made (the read-only run has none)");
    }

    {
        // 12. updateSwitchChanged once per change.
        Fixture f;
        Counter counter;
        auto checker = f.make();
        checker->addListener (&counter);
        checker->setCheckOn (false);
        expect (counter.switchCalls == 1, "12: off: told once");
        checker->setCheckOn (false);
        expect (counter.switchCalls == 1, "12: off again: not told");
        checker->setCheckOn (true);
        expect (counter.switchCalls == 2, "12: on: told once");
        expect (saved (*checker) && counter.switchCalls == 2, "12: the write confirmed: not told again");
        checker->removeListener (&counter);
    }

    {
        // 13. The message thread never waits for the writer.
        Fixture f;
        auto checker = f.make();
        const auto start = juce::Time::getMillisecondCounterHiRes();

        for (int i = 0; i < 20; ++i)
        {
            checker->dismiss ("0." + juce::String (20 + i));
            checker->setCheckOn (i % 2 == 1);
        }

        const auto took = juce::Time::getMillisecondCounterHiRes() - start;
        expect (took < 50.0, "13: 40 calls take " + juce::String (took, 1) + " ms (under 50)");
        expect (saved (*checker), "13: all written");
        expect (f.value (key::updateCheck) == "1" && f.value (key::dismissedVersion) == "0.39"
                    && f.value (key::dismissedVersions) == "0.32 0.33 0.34 0.35 0.36 0.37 0.38 0.39",
                "13: the file holds the last values: " + f.value (key::dismissedVersions));
    }
}

// 26. The list of dismissed versions
void testDismissedList()
{
    using key = Settings::key;
    const juce::StringArray none;

    {
        Fixture f;
        const Settings settings (f.file);
        settings.storeDismissed (juce::StringArray { "0.10.2" });
        settings.storeDismissed (juce::StringArray { "0.10.3" });
        const auto both = settings.read();
        expect (both.has_value() && both->dismissedVersions == juce::StringArray { "0.10.2", "0.10.3" } && both->dismissedVersion == "0.10.3",
                "0.10.2, then 0.10.3: both kept, newest last");
        expect (both.has_value() && ! noticeFor (newerReply ("0.10.2"), "0.4.1", both->dismissedVersions, Platform::other, "LufsMaxx").has_value(),
                "the latest back to 0.10.2 (a rollback): no notice");
        expect (noticeFor (newerReply ("0.10.2"), "0.4.1", juce::StringArray { "0.10.3" }, Platform::other, "LufsMaxx").has_value(),
                "only 0.10.3 dismissed, latest 0.10.2 (older, never dismissed): the notice (owner rule: that exact version)");
        expect (noticeFor (newerReply ("0.10.1"), "0.4.1", juce::StringArray { "0.10.2" }, Platform::other, "LufsMaxx").has_value(),
                "dismissed 0.10.2, the store rolls back to 0.10.1 (never dismissed): the notice");
        expect (noticeFor (newerReply ("0.4.2"), "0.4.1", juce::StringArray { "0.5.0" }, Platform::other, "LufsMaxx").has_value(),
                "dismissed 0.5.0, the store pulls it and serves 0.4.2: the notice");
        expect (noticeFor (newerReply ("0.11.0"), "0.4.1", juce::StringArray { "10.0.0" }, Platform::other, "LufsMaxx").has_value(),
                "a wrong 10.0.0 dismissed, the real 0.11.0 later: the notice");
        expect (noticeFor (newerReply ("0.10.3"), "0.4.1", juce::StringArray { "0.10.2" }, Platform::other, "LufsMaxx").has_value(),
                "dismissed 0.10.2, latest 0.10.3 (newer): the notice");
        expect (! noticeFor (newerReply ("0.10.2.0"), "0.4.1", juce::StringArray { "0.10.2" }, Platform::other, "LufsMaxx").has_value(),
                "dismissed 0.10.2, latest 0.10.2.0 (the same version): no notice");
        expect (isDismissed ("0.10.2", juce::StringArray { "0.10.2" }) && ! isDismissed ("0.10.1", juce::StringArray { "0.10.2" })
                    && ! isDismissed ("0.10.3", juce::StringArray { "0.10.2" }) && ! isDismissed ("0.10.1", juce::StringArray { "not a version" }),
                "isDismissed: that exact version only (entries that are not versions hide nothing)");
        expect (noticeFor (newerReply ("0.10.2"), "0.4.1", juce::StringArray { "0.9.0" }, Platform::other, "LufsMaxx").has_value(),
                "0.9.0 dismissed, latest 0.10.2: the notice");

        settings.storeDismissed (juce::StringArray { "v0.10.2" });
        expect (f.value (key::dismissedVersions) == "0.10.3 0.10.2", "a version dismissed again moves to the end, once");

        for (int i = 0; i < 9; ++i)
            settings.storeDismissed (juce::StringArray { "1." + juce::String (i) });

        expect (f.value (key::dismissedVersions) == "1.1 1.2 1.3 1.4 1.5 1.6 1.7 1.8" && f.value (key::dismissedVersion) == "1.8",
                "nine dismissals keep the last 8: " + f.value (key::dismissedVersions));
    }

    {
        Fixture f;
        f.writeRaw ({ { key::dismissedVersion, "0.10.2" } });
        const Settings settings (f.file);
        const auto old = settings.read();
        expect (old.has_value() && old->dismissedVersions == juce::StringArray { "0.10.2" }
                    && ! noticeFor (newerReply(), "0.4.1", old->dismissedVersions, Platform::other, "LufsMaxx").has_value(),
                "an older build's file (only updateDismissedVersion): still dismissed");
        settings.storeDismissed (juce::StringArray { "0.10.3" });
        expect (f.value (key::dismissedVersions) == "0.10.2 0.10.3" && f.value (key::dismissedVersion) == "0.10.3",
                "and the next dismissal keeps it, first");
    }

    {
        // Two dismissals before the writer runs: both reach the file.
        Fixture f;
        Gate gate;
        auto config = f.config();
        config.pauseForTests = gate.function();
        Checker checker (config);
        gate.writer.close();
        checker.dismiss ("0.10.2");
        checker.dismiss ("0.10.3");
        expect (pumpUntil ([&] { return gate.writer.isReached(); }), "the writer waits");
        gate.writer.open();
        expect (pumpUntil ([&] { return ! checker.isWriting(); }), "written");
        expect (f.value (key::dismissedVersions) == "0.10.2 0.10.3" && f.value (key::dismissedVersion) == "0.10.3",
                "two dismissals before the writer runs: both in the file");
    }

    {
        // Two checkers (two processes, as far as the file goes): neither writes over the other.
        Fixture f;
        auto a = f.make();
        auto b = f.make();
        a->dismiss ("0.10.2");
        expect (pumpUntil ([&] { return ! a->isWriting(); }), "A written");
        b->dismiss ("0.10.3");
        expect (pumpUntil ([&] { return ! b->isWriting(); }), "B written");
        expect (f.value (key::dismissedVersions) == "0.10.2 0.10.3", "the file keeps both: " + f.value (key::dismissedVersions));
    }

    expect (none.isEmpty(), "(nothing dismissed is an empty list)");
}

// 27. A failed save gives up at once and leaves nothing behind
void testSaveFailure()
{
    Fixture f;
    f.folder.createDirectory();
    const auto blocker = f.folder.getChildFile ("Anymeans");
    const juce::String text ("a file where a folder should be");
    blocker.replaceWithText (text);

    {
        const Settings settings (f.file);
        const auto start = juce::Time::getMillisecondCounter();
        const auto stored = settings.storeDismissed (juce::StringArray { "0.10.2" });
        const auto took = juce::Time::getMillisecondCounter() - start;
        expect (! stored && took < (juce::uint32) (Settings::lockWaitMs + 100), "the save fails, in " + juce::String (took) + " ms");
        expect (! settings.storeCheckOn (false), "a switch write fails the same way");
    }

    expect (blocker.existsAsFile() && blocker.loadFileAsString() == text, "nothing wrote over the file in the folder's place");

    Fixture other;
    const Settings working (other.file);
    expect (working.storeCheckOn (false) && other.value (Settings::key::updateCheck) == "0", "the next Settings on a normal file still works");
}

// 29. The panel opens during the start delay: the file is read at once
void testRereadInStartDelay()
{
    using key = Settings::key;
    const auto wait = [] (int ms) { pumpUntil ([] { return false; }, ms); };

    {
        // The file says off; nothing has read it yet, so the switch shows the default, on.
        Fixture f;
        Settings (f.file).storeReply (newerReply(), t0 - 2 * day);
        f.writeRaw ({ { key::updateCheck, "0" } });
        Counter counter;
        auto config = f.config();
        config.startDelayMs = 400;
        Checker checker (config);
        checker.addListener (&counter);

        checker.editorOpened();
        expect (checker.isCheckOn() && checker.isBusy(), "1: before any read: the default (on), the start delay running");

        const auto start = juce::Time::getMillisecondCounter();
        checker.reread();   // the About and settings panel opened 0 ms into the 400 ms delay
        const auto readSoon = pumpUntil ([&] { return ! checker.isCheckOn(); }, 2000);
        const auto took = juce::Time::getMillisecondCounter() - start;
        expect (readSoon && took < 200, "1: the panel reads the file at once: off after " + juce::String (took) + " ms (the delay is 400)");
        expect (counter.switchCalls == 1, "1: updateSwitchChanged once");

        wait (700);
        expect (! checker.isBusy() && f.store.gets == 0 && f.store.transports == 0, "1: off: no run follows, no request");
        expect (! checker.getNotice().has_value() && counter.switchCalls == 1, "1: no notice; the switch did not change again");
        checker.removeListener (&counter);
    }

    {
        // The file says on (no key): the read, then the check the delay was for: one request.
        Fixture f;
        auto config = f.config();
        config.startDelayMs = 300;
        Checker checker (config);

        checker.editorOpened();
        checker.reread();
        checker.reread();   // twice: still one read at a time
        expect (pumpUntil ([&] { return f.store.gets == 1 && ! checker.isBusy(); }), "2: on: the read, then the delayed check: 1 request");
        expect (checker.getNotice().has_value() && f.store.transports == 1, "2: the notice; one transport (reads have none)");
    }

    {
        // The editor closes right after the panel read: the delayed check never starts.
        Fixture f;
        auto config = f.config();
        config.startDelayMs = 300;
        Checker checker (config);

        checker.editorOpened();
        checker.reread();
        checker.editorClosed();
        wait (700);
        expect (! checker.isBusy() && f.store.gets == 0 && f.store.transports == 0, "3: closed after the read: no check, no request");
    }
}

// 30. A dismissal whose write failed is written again
void testDismissRetry()
{
    using key = Settings::key;

    const auto block = [] (Fixture& f)
    {
        f.folder.createDirectory();
        f.folder.getChildFile ("Anymeans").replaceWithText ("a file where a folder should be");
    };

    const auto unblock = [] (Fixture& f)
    {
        f.folder.getChildFile ("Anymeans").deleteFile();
        f.file.getParentDirectory().createDirectory();
    };

    {
        Fixture f;
        block (f);
        Checker checker (f.config());
        checker.dismiss ("0.10.2");
        expect (pumpUntil ([&] { return ! checker.isWriting() && checker.getUnsavedDismissals().contains ("0.10.2"); }),
                "1: the write fails: 0.10.2 waits to be written again");

        unblock (f);
        checker.reread();   // the panel opened
        expect (pumpUntil ([&] { return ! checker.isWriting() && ! checker.isBusy() && checker.getUnsavedDismissals().isEmpty(); }),
                "1: reread(): written, nothing left");
        expect (f.value (key::dismissedVersions) == "0.10.2" && f.value (key::dismissedVersion) == "0.10.2",
                "1: the file holds 0.10.2: " + f.value (key::dismissedVersions));
    }

    {
        Fixture f;
        block (f);
        Checker checker (f.config());
        checker.dismiss ("0.10.2");
        expect (pumpUntil ([&] { return ! checker.isWriting() && checker.getUnsavedDismissals().size() == 1; }), "2: the first write fails");

        unblock (f);
        checker.dismiss ("0.10.3");   // the next dismissal takes the failed one with it
        expect (pumpUntil ([&] { return ! checker.isWriting() && checker.getUnsavedDismissals().isEmpty(); }), "2: written");
        expect (f.value (key::dismissedVersions) == "0.10.2 0.10.3", "2: both in the file, in order: " + f.value (key::dismissedVersions));
    }

    {
        Fixture f;
        block (f);

        {
            Checker checker (f.config());
            checker.dismiss ("0.10.4");
            expect (pumpUntil ([&] { return ! checker.isWriting() && checker.getUnsavedDismissals().size() == 1; }), "3: the write fails");
            unblock (f);
        }   // the checker goes: one last try

        expect (f.value (key::dismissedVersions) == "0.10.4", "3: the checker's last try, as it goes, writes it: " + f.value (key::dismissedVersions));
    }
}

// 31. Another process's slow request: this one reads its reply once it must have ended
void testSlowOtherProcess()
{
    Fixture f;
    f.store.mode = Store::Mode::blockUntilReleased;
    auto a = f.make();
    auto b = f.make();

    a->editorOpened();
    expect (pumpUntil ([&] { return f.store.getStarted.load(); }), "A's request waits (a slow store)");

    b->editorOpened();   // B: not due (A claimed it), no reply in the file yet
    pumpUntil ([] { return false; }, 150);
    expect (! b->getNotice().has_value() && b->isBusy(), "B shows nothing yet, and waits to read A's reply");

    f.store.released.signal();
    expect (pumpUntil ([&] { return a->getNotice().has_value() && b->getNotice().has_value(); }, 4000),
            "A's reply comes: B reads it from the file and shows the notice too");
    expect (pumpUntil ([&] { return ! a->isBusy() && ! b->isBusy(); }) && f.store.gets == 1 && f.store.transports == 2,
            "one request in all; two transports (A's and B's first run): B's follow-up had none, it only read the file");

    // A reply already in the file: no follow-up read.
    b->editorClosed();
    b->editorOpened();
    expect (pumpUntil ([&] { return ! b->isBusy(); }, 1000), "with the reply in the file, B's next run ends at once");
}

// 28. The lock's name
void testLockName()
{
    const auto name = Settings::lockName();
   #if JUCE_LINUX || JUCE_BSD
    expect (name == "AnymeansLufsMaxxSettings-" + juce::String ((int) getuid()), "Linux: one lock per user: " + name);
   #else
    expect (name == "AnymeansLufsMaxxSettings", "one name: " + name);
   #endif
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
        { "cut at a word end", testCutAtWord },
        { "24 h rule", testDue },
        { "endpoint", testEndpoint },
        { "environment", testEnvironment },
        { "user settings file", testSettingsFile },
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
        { "checker: the Check for updates switch", testSwitch },
        { "dismissed versions", testDismissedList },
        { "settings: a failed save", testSaveFailure },
        { "settings: the lock name", testLockName },
        { "checker: the panel reads during the start delay", testRereadInStartDelay },
        { "checker: a failed dismissal write is retried", testDismissRetry },
        { "checker: another process's slow request", testSlowOtherProcess },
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
