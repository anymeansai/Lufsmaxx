#include "UpdateRules.h"

namespace update
{

namespace
{
    bool isAsciiLetterOrDigit (juce::juce_wchar c) noexcept
    {
        return isDigit (c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    }

    /** The characters a URL from the store may hold (see safeHttpsUrl()). */
    bool isUrlCharacter (juce::juce_wchar c) noexcept
    {
        static const juce::String punctuation ("-._~:/?#&+,;=%");
        return isAsciiLetterOrDigit (c) || punctuation.containsChar (c);
    }

    /** "host" or "host:port": a host of letters, digits, '.' and '-', and up to 5 digits of port. */
    bool isHostAndPort (const juce::String& hostAndPort)
    {
        const auto host = hostAndPort.upToFirstOccurrenceOf (":", false, false);
        const auto hasPort = hostAndPort.containsChar (':');
        const auto port = hostAndPort.fromFirstOccurrenceOf (":", false, false);

        if (host.isEmpty() || ! host.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-"))
            return false;

        return ! hasPort || (port.isNotEmpty() && port.length() <= 5 && port.containsOnly ("0123456789"));
    }

    /** Unicode's format characters (general category Cf, Unicode 15): invisible, and some of
        them reorder or hide the text round them. */
    bool isFormatCharacter (juce::juce_wchar c) noexcept
    {
        struct Range { juce::juce_wchar first, last; };

        static constexpr Range formatCharacters[] = {
            { 0x00ad, 0x00ad },     // soft hyphen
            { 0x0600, 0x0605 },     // Arabic number signs
            { 0x061c, 0x061c },     // Arabic letter mark
            { 0x06dd, 0x06dd }, { 0x070f, 0x070f }, { 0x0890, 0x0891 }, { 0x08e2, 0x08e2 },
            { 0x180e, 0x180e },     // Mongolian vowel separator
            { 0x200b, 0x200f },     // zero-width characters and bidi marks
            { 0x202a, 0x202e },     // bidi embedding and override
            { 0x2060, 0x2064 },     // word joiner, invisible operators
            { 0x2066, 0x206f },     // bidi isolates and deprecated format characters
            { 0xfeff, 0xfeff },     // zero-width no-break space
            { 0xfff9, 0xfffb },     // interlinear annotation
            { 0x110bd, 0x110bd }, { 0x110cd, 0x110cd }, { 0x13430, 0x1343f }, { 0x1bca0, 0x1bca3 },
            { 0x1d173, 0x1d17a },   // musical symbol format characters
            { 0xe0001, 0xe0001 },   // language tag
            { 0xe0020, 0xe007f },   // tag characters
        };

        for (const auto& range : formatCharacters)
            if (c >= range.first && c <= range.last)
                return true;

        return false;
    }

    bool isLineBreakOrControl (juce::juce_wchar c) noexcept
    {
        return c < 0x20 || (c >= 0x7f && c <= 0x9f) || c == 0x2028 || c == 0x2029;
    }
}

//==============================================================================
std::optional<std::vector<int>> parseVersion (const juce::String& text)
{
    auto s = text.trim();

    if (s.startsWithChar ('v') || s.startsWithChar ('V'))
        s = s.substring (1);

    if (s.isEmpty())
        return std::nullopt;

    juce::StringArray parts;
    parts.addTokens (s, ".", {});

    if (parts.size() < 1 || parts.size() > 4)
        return std::nullopt;

    std::vector<int> numbers;

    for (const auto& part : parts)
    {
        if (part.isEmpty() || part.length() > 9 || ! part.containsOnly ("0123456789"))
            return std::nullopt;

        numbers.push_back (part.getIntValue());
    }

    return numbers;
}

std::optional<int> compareVersions (const juce::String& a, const juce::String& b)
{
    const auto x = parseVersion (a), y = parseVersion (b);

    if (! x.has_value() || ! y.has_value())
        return std::nullopt;

    for (size_t i = 0; i < std::max (x->size(), y->size()); ++i)
    {
        const auto left = i < x->size() ? (*x)[i] : 0;
        const auto right = i < y->size() ? (*y)[i] : 0;

        if (left != right)
            return left < right ? -1 : 1;
    }

    return 0;
}

juce::String normaliseVersion (const juce::String& text)
{
    const auto numbers = parseVersion (text);

    if (! numbers.has_value())
        return {};

    juce::StringArray parts;

    for (auto n : *numbers)
        parts.add (juce::String (n));

    return parts.joinIntoString (".");
}

//==============================================================================
std::optional<Reply> parseReply (const juce::String& body)
{
    if (body.getNumBytesAsUTF8() > (size_t) maxReplyBytes)
        return std::nullopt;

    juce::var json;

    if (juce::JSON::parse (body, json).failed())
        return std::nullopt;

    auto* object = json.getDynamicObject();

    if (object == nullptr || json.isArray())
        return std::nullopt;

    const auto ok = object->getProperty ("ok");

    if (! ok.isBool() || ! (bool) ok)
        return std::nullopt;

    if (! object->hasProperty ("latestVersion"))
        return std::nullopt;

    Reply reply;
    const auto latest = object->getProperty ("latestVersion");

    if (! latest.isVoid())   // JSON null: the store has no release yet
    {
        if (! latest.isString())
            return std::nullopt;

        reply.latestVersion = normaliseVersion (latest.toString());

        if (reply.latestVersion.isEmpty())
            return std::nullopt;
    }

    reply.downloadUrl = safeHttpsUrl (object->getProperty ("downloadUrl"));
    reply.downloadUrlMac = safeHttpsUrl (object->getProperty ("downloadUrlMac"));
    reply.notesUrl = safeHttpsUrl (object->getProperty ("notesUrl"));
    reply.message = cleanMessage (object->getProperty ("message"));
    return reply;
}

juce::String safeHttpsUrl (const juce::var& value)
{
    if (! value.isString())
        return {};

    const auto url = value.toString().trim();

    if (url.length() > maxUrlLength || ! url.startsWithIgnoreCase ("https://"))
        return {};

    for (auto c : url)
        if (! isUrlCharacter (c))
            return {};

    const auto rest = url.substring (8);
    const auto hostEnd = rest.indexOfAnyOf ("/?#");
    const auto hostAndPort = hostEnd < 0 ? rest : rest.substring (0, hostEnd);

    return isHostAndPort (hostAndPort) ? url : juce::String();
}

juce::String cleanMessage (const juce::var& value)
{
    if (! value.isString())
        return {};

    juce::String text;
    auto lastWasSpace = true;   // drops leading spaces

    for (auto c : value.toString())
    {
        if (isFormatCharacter (c))
            continue;

        if (isLineBreakOrControl (c) || juce::CharacterFunctions::isWhitespace (c))
        {
            if (! lastWasSpace)
                text += ' ';

            lastWasSpace = true;
            continue;
        }

        text += c;
        lastWasSpace = false;
    }

    text = text.trim();

    if (text.length() > maxMessageLength)
    {
        // Cut before the word that does not fit whole (a hard cut when the last space is far back),
        // then an ellipsis, also after a whole sentence: the hover help shows that text is missing.
        auto cut = text.substring (0, maxMessageLength - 1);
        const auto space = cut.lastIndexOfChar (' ');

        if (text[maxMessageLength - 1] != ' ' && space >= maxMessageLength * 2 / 3)
            cut = cut.substring (0, space);

        const auto trimmed = cut.trimCharactersAtEnd (" ,;:.-");
        text = (trimmed.isNotEmpty() ? trimmed : cut.trimEnd()) + ellipsis;
    }

    return text;
}

Platform thisPlatform() noexcept
{
   #if JUCE_MAC
    return Platform::mac;
   #elif JUCE_WINDOWS
    return Platform::windows;
   #else
    return Platform::other;
   #endif
}

juce::String downloadUrlFor (const Reply& reply, Platform platform)
{
    // Each platform its own installer, never another page in its place (no notesUrl).
    return platform == Platform::windows ? reply.downloadUrl : reply.downloadUrlMac;   // mac and other (Linux, dev only)
}

bool isDismissed (const juce::String& version, const juce::StringArray& dismissed)
{
    for (const auto& d : dismissed)
        if (compareVersions (version, d).value_or (1) == 0)
            return true;

    return false;
}

bool isHiddenByDismissal (const juce::String& version, const juce::StringArray& dismissed)
{
    for (const auto& d : dismissed)
        if (compareVersions (version, d).value_or (1) <= 0)
            return true;

    return false;
}

std::optional<Notice> noticeFor (const Reply& reply, const juce::String& currentVersion,
                                 const juce::StringArray& dismissedVersions, Platform platform,
                                 const juce::String& productName)
{
    const auto latest = normaliseVersion (reply.latestVersion);

    if (latest.isEmpty() || compareVersions (latest, currentVersion).value_or (0) <= 0)
        return std::nullopt;

    if (isHiddenByDismissal (latest, dismissedVersions))
        return std::nullopt;

    Notice notice;
    notice.version = latest;
    notice.url = downloadUrlFor (reply, platform);   // may be empty: no Download key
    notice.fromServer = reply.message.isNotEmpty();
    notice.text = notice.fromServer ? reply.message : builtText (productName, latest);
    return notice;
}

juce::String builtText (const juce::String& productName, const juce::String& version)
{
    return productName + " " + version + " is available";
}

juce::String cutAtWord (const juce::String& text, const std::function<bool (const juce::String&)>& fits)
{
    // From the last word end back to the first: the first start that fits is the longest. A line
    // that ends on a one-letter word ("adds a…") reads as broken: the word before is tried instead.
    for (auto end = text.lastIndexOfChar (' '); end > 0; end = text.substring (0, end).lastIndexOfChar (' '))
    {
        const auto start = text.substring (0, end).trimCharactersAtEnd (" ,;:.-");
        const auto lastWord = start.fromLastOccurrenceOf (" ", false, false);
        const auto endsOnOneLetter = start.containsChar (' ') && lastWord.length() == 1
                                     && juce::CharacterFunctions::isLetter (lastWord[0]);

        if (start.isNotEmpty() && ! endsOnOneLetter && fits (start + ellipsis))
            return start + ellipsis;
    }

    return {};
}

bool isDue (juce::int64 lastCheckMs, juce::int64 nowMs) noexcept
{
    return lastCheckMs <= 0 || nowMs < lastCheckMs || nowMs - lastCheckMs >= checkIntervalMs;
}

juce::String versionUrl (const juce::String& baseUrl, const juce::String& productId)
{
    return baseUrl.trim().trimCharactersAtEnd ("/") + "/api/version?product=" + juce::URL::addEscapeChars (productId, true);
}

bool endpointAllowed (const juce::String& baseUrl)
{
    const auto base = baseUrl.trim().trimCharactersAtEnd ("/");

    if (base.startsWithIgnoreCase ("https://"))
        return safeHttpsUrl (base).isNotEmpty();

    if (! base.startsWithIgnoreCase ("http://"))
        return false;

    for (auto c : base)
        if (! isUrlCharacter (c))
            return false;

    const auto rest = base.substring (7);
    const auto hostEnd = rest.indexOfAnyOf ("/?#");
    const auto hostAndPort = hostEnd < 0 ? rest : rest.substring (0, hostEnd);
    const auto host = hostAndPort.upToFirstOccurrenceOf (":", false, false);

    return isHostAndPort (hostAndPort) && (host == "127.0.0.1" || host.equalsIgnoreCase ("localhost"));
}

bool disabledByEnvironment()
{
    const auto value = juce::SystemStats::getEnvironmentVariable (disableVariable, {});
    return value.isNotEmpty() && value != "0";
}

} // namespace update
