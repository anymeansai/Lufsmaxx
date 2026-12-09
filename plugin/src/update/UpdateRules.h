#pragma once

#include <functional>
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

/** The update check: once a day the plug-in asks the AnyMeans Audio store whether a newer LufsMaxx
    is out, and shows a small notice in the editor if one is (UpdateChecker.h, UpdateUI.h). The
    user can turn it off in the About and settings panel ("Check for updates"). */
namespace update
{

/* The rules of the update check, as plain functions with no state, threads or files, so the
   tests can check every case. Any thread. */

inline constexpr juce::int64 checkIntervalMs = 24 * 60 * 60 * 1000;   // at most one request a day
inline constexpr int requestTimeoutMs = 5000;    // the whole request: the watchdog cancels it then
inline constexpr int transportMarginMs = 500;    // the transport's own time-out is this much shorter, so it normally ends first
inline constexpr int watchdogTickMs = 100;       // how often the watchdog looks while a request runs
inline constexpr int followUpMarginMs = 1000;    // another process's request: read its reply this long after its time-out
inline constexpr int startDelayMs = 3000;        // after the editor opens
inline constexpr int maxReplyBytes = 16 * 1024;  // a bigger reply is ignored (the real one is ~400 bytes)
inline constexpr int maxMessageLength = 300;     // characters, after cleaning: what the hover help shows at most
inline constexpr int maxDismissedVersions = 8;   // dismissed versions the user settings file keeps
inline constexpr int maxUrlLength = 2048;
inline constexpr const char* disableVariable = "LUFSMAXX_NO_UPDATE_CHECK";

/** "…", the one ellipsis the update check prints. */
inline const juce::String ellipsis { juce::CharPointer_UTF8 ("\xe2\x80\xa6") };

inline bool isDigit (juce::juce_wchar c) noexcept   { return c >= '0' && c <= '9'; }

/** A version as numbers: "0.10.2" -> { 0, 10, 2 }. Accepts surrounding spaces and one leading
    'v' or 'V'; 1 to 4 parts, each 1 to 9 digits. Anything else (letters, "-beta", "1..2", "1.")
    is not a version: nothing. */
std::optional<std::vector<int>> parseVersion (const juce::String&);

/** -1, 0 or 1; missing parts count as 0, so "1.0" equals "1.0.0". Nothing if either is not a version. */
std::optional<int> compareVersions (const juce::String& a, const juce::String& b);

/** "0.10.2" for any accepted spelling ("v0.10.2", " 0.10.2 "); empty if not a version. */
juce::String normaliseVersion (const juce::String&);

/** What a good reply said. latestVersion is empty when the store has no release (null). */
struct Reply
{
    juce::String latestVersion;                           // normalised, or empty
    juce::String downloadUrl, downloadUrlMac, notesUrl;   // each safeHttpsUrl() or empty
    juce::String message;                                 // cleanMessage() or empty

    bool operator== (const Reply&) const = default;
};

/** The reply body of GET /api/version, or nothing when it is not a good reply: over
    maxReplyBytes, not a JSON object, "ok" not the boolean true, "latestVersion" missing, or
    present but neither null nor a string that is a version. URLs that fail safeHttpsUrl() and a
    message that is not a string become empty; "product" and anything else in the reply are never
    used. */
std::optional<Reply> parseReply (const juce::String& body);

/** `value` if it is a string that is a safe https:// URL, else empty. Safe: trimmed, at most
    maxUrlLength, starts with "https://" (any case), a non-empty host of letters, digits, '.' and
    '-' with an optional ":port", and every character in  A-Z a-z 0-9 - . _ ~ : / ? # & + , ; = %
    (no spaces, quotes, '$', '`', '\', '@', '<', '>', non-ASCII). The set matters on Linux, where
    JUCE hands the URL to /bin/sh inside double quotes without escaping. */
juce::String safeHttpsUrl (const juce::var& value);

/** Server text made safe to show on one line: a string, control characters (< 0x20, 0x7f-0x9f)
    and U+2028/U+2029 turned into spaces, every Unicode format character (category Cf: bidi
    controls and marks, zero-width characters, the soft hyphen, word joiners, invisible
    operators, tag characters) removed, runs of whitespace made one space,
    trimmed, cut to at most maxMessageLength characters when longer: before the word that does
    not fit whole (unless that word is very long), then an ellipsis, so a cut always shows.
    Empty for anything else. */
juce::String cleanMessage (const juce::var& value);

/** other: Linux and anything else, development only (LufsMaxx ships no installer there): it uses
    the Mac link, so a development run shows what Mac users see. */
enum class Platform { mac, windows, other };

/** JUCE_MAC / JUCE_WINDOWS / anything else. */
Platform thisPlatform() noexcept;

/** The installer the Download key opens: Windows downloadUrl; macOS (and other, see Platform)
    downloadUrlMac. Never notesUrl. Empty when the store sent none for this platform, or one that
    failed safeHttpsUrl(): the notice then has no Download key. */
juce::String downloadUrlFor (const Reply&, Platform);

/** What the editor shows. */
struct Notice
{
    juce::String version;      // normalised, e.g. "0.10.2"
    juce::String text;         // the server's message, or builtText(): "LufsMaxx 0.10.2 is available"
    juce::String url;          // the installer for this platform (safe https), or empty: no Download key
    bool fromServer = false;   // text is the server's message

    bool operator== (const Notice&) const = default;
};

/** True when `version` equals (compared as versions: "1.0" equals "1.0.0") one of `dismissed`:
    it is on the list already. */
bool isDismissed (const juce::String& version, const juce::StringArray& dismissed);

/** True when `version` is one of `dismissed` or older than one of them (compared as versions).
    The notice never comes back for a version the user dismissed, nor for an older one after a
    store rollback: dismissing 0.10.2 also hides 0.10.1. A newer version (0.10.3) shows. */
bool isHiddenByDismissal (const juce::String& version, const juce::StringArray& dismissed);

/** The notice for `reply`, or nothing: no notice unless latestVersion is a version newer than
    `currentVersion` (which must itself be a version) and not hidden by `dismissedVersions`
    (isHiddenByDismissal). The text is the store's message, or builtText() when there is none, whatever
    the version's length (NoticeBar fits a long one on screen; the hover help holds it whole).
    The notice holds the installer for `platform` (downloadUrlFor), or an empty url (no Download
    key). */
std::optional<Notice> noticeFor (const Reply& reply, const juce::String& currentVersion,
                                 const juce::StringArray& dismissedVersions, Platform platform,
                                 const juce::String& productName);

/** "<productName> <version> is available", for example "LufsMaxx 0.10.2 is available". */
juce::String builtText (const juce::String& productName, const juce::String& version);

/** The longest start of `text` that ends at a word end (before a space) and, with an ellipsis
    added, passes `fits`; trailing spaces and , ; : . - are dropped before the ellipsis. A start
    that would end on a one-letter word ("adds a…") steps back one more word, unless that word is
    the first. Empty when not even the first word fits. (Text that fits whole is the caller's to
    keep.) */
juce::String cutAtWord (const juce::String& text, const std::function<bool (const juce::String&)>& fits);

/** True when a check is due: never checked (lastCheckMs <= 0), a clock that went back
    (nowMs < lastCheckMs), or checkIntervalMs or more since. */
bool isDue (juce::int64 lastCheckMs, juce::int64 nowMs) noexcept;

/** "<base>/api/version?product=<id>" (base trimmed of spaces and trailing '/', the ID escaped). */
juce::String versionUrl (const juce::String& baseUrl, const juce::String& productId);

/** True for a base URL the plug-in may ask: https:// (as safeHttpsUrl), or http:// only on
    127.0.0.1 or localhost (a local test server), with an optional port. */
bool endpointAllowed (const juce::String& baseUrl);

/** True when the environment variable LUFSMAXX_NO_UPDATE_CHECK is set, non-empty and not "0". */
bool disabledByEnvironment();

} // namespace update
