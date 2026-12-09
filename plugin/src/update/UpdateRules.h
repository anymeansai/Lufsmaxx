#pragma once

#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

/** The update check: once a day the plug-in asks the AnyMeans store whether a newer LufsMaxx is
    out, and shows a small notice in the editor if one is (UpdateChecker.h, UpdateUI.h). */
namespace update
{

/* The rules of the update check, as plain functions with no state, threads or files, so the
   tests can check every case. Any thread. */

inline constexpr juce::int64 checkIntervalMs = 24 * 60 * 60 * 1000;   // at most one request a day
inline constexpr int requestTimeoutMs = 5000;
inline constexpr int watchdogMarginMs = 2000;    // the stream is cancelled at timeout + this
inline constexpr int startDelayMs = 3000;        // after the editor opens
inline constexpr int maxReplyBytes = 16 * 1024;  // a bigger reply is ignored (the real one is ~400 bytes)
inline constexpr int maxMessageLength = 120;     // characters, after cleaning
inline constexpr int maxVersionLength = 15;      // characters of a normalised version the notice will show
inline constexpr int maxUrlLength = 2048;
inline constexpr const char* disableVariable = "LUFSMAXX_NO_UPDATE_CHECK";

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
    not fit whole (unless that word is very long), then an ellipsis unless the cut ends a
    sentence. Empty for anything else. */
juce::String cleanMessage (const juce::var& value);

enum class Platform { mac, windows, other };

/** JUCE_MAC / JUCE_WINDOWS / anything else. */
Platform thisPlatform() noexcept;

/** The page the Download key opens: macOS downloadUrlMac, Windows downloadUrl, each falling
    back to notesUrl; other platforms (Linux, where LufsMaxx ships no installer) notesUrl. Empty
    when there is none. */
juce::String downloadUrlFor (const Reply&, Platform);

/** What the editor shows. */
struct Notice
{
    juce::String version;      // normalised, e.g. "0.10.2"
    juce::String text;         // the server's message, or "LufsMaxx 0.10.2 is available"
    juce::String url;          // safe https URL for this platform
    bool fromServer = false;   // text is the server's message

    bool operator== (const Notice&) const = default;
};

/** The notice for `reply`, or nothing: no notice unless latestVersion is a version newer than
    `currentVersion` (which must itself be a version), at most maxVersionLength characters once
    normalised (a longer one could not be shown), not equal to `dismissedVersion` (compared as
    versions: dismissing "1.0" also covers "1.0.0"), and there is a download URL for
    `platform`. */
std::optional<Notice> noticeFor (const Reply& reply, const juce::String& currentVersion,
                                 const juce::String& dismissedVersion, Platform platform,
                                 const juce::String& productName);

/** The lines the notice may show, in order of preference. With a server message: the message,
    then the three built forms. Without one: the three built forms, "LufsMaxx 0.10.2 is
    available", "0.10.2 is available", "0.10.2 available". The full view shows the message
    whenever there is one, cut with an ellipsis if it does not fit; the compact view, which has
    room for about 15 characters, shows the first line that fits whole and cuts the last if none
    does. The whole message is always in the hover help (UpdateUI.h). */
juce::StringArray displayForms (const Notice&, const juce::String& productName);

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
