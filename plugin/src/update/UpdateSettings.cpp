#include "UpdateSettings.h"

#include <chrono>
#include <mutex>

#if JUCE_LINUX || JUCE_BSD
 #include <unistd.h>
#endif

namespace update
{

namespace
{
    juce::int64 timeValue (const juce::PropertySet& p, const char* name)
    {
        return juce::jmax<juce::int64> (0, p.getValue (name).trim().getLargeIntValue());
    }

    /** The message as stored (Base64 of UTF-8), cleaned again; empty if it does not decode. */
    juce::String decodeMessage (const juce::String& stored)
    {
        if (stored.isEmpty())
            return {};

        juce::MemoryOutputStream bytes;

        if (! juce::Base64::convertFromBase64 (bytes, stored.trim()))
            return {};

        const auto* data = static_cast<const char*> (bytes.getData());
        const auto size = (int) bytes.getDataSize();

        if (size == 0 || ! juce::CharPointer_UTF8::isValidString (data, size))
            return {};

        return cleanMessage (juce::String::fromUTF8 (data, size));
    }

    /** Removes from `list` every version equal to `version` (compared as numbers). */
    void removeVersion (juce::StringArray& list, const juce::String& version)
    {
        for (int i = list.size(); --i >= 0;)
            if (compareVersions (list[i], version).value_or (1) == 0)
                list.remove (i);
    }

    /** The dismissed versions in `p`, oldest first: updateDismissedVersions (each normalised,
        anything else dropped, no repeats), with an older build's updateDismissedVersion put first
        when the list does not have it; the last maxDismissedVersions. */
    juce::StringArray readDismissed (const juce::PropertySet& p)
    {
        using key = Settings::key;
        juce::StringArray list;

        for (const auto& token : juce::StringArray::fromTokens (p.getValue (key::dismissedVersions), " ", {}))
        {
            const auto v = normaliseVersion (token);

            if (v.isNotEmpty())
            {
                removeVersion (list, v);
                list.add (v);
            }
        }

        const auto single = normaliseVersion (p.getValue (key::dismissedVersion));

        if (single.isNotEmpty() && ! isDismissed (single, list))
            list.insert (0, single);

        while (list.size() > maxDismissedVersions)
            list.remove (0);

        return list;
    }

    /** What `p` holds, every value checked again with the same rules as a reply: a hand-edited
        or damaged file cannot put anything else on screen. */
    Settings::Stored readStored (const juce::PropertySet& p)
    {
        using key = Settings::key;
        Settings::Stored s;

        s.checkedAt = timeValue (p, key::checkedAt);
        s.dismissedVersions = readDismissed (p);
        s.dismissedVersion = s.dismissedVersions.isEmpty() ? juce::String() : s.dismissedVersions[s.dismissedVersions.size() - 1];
        s.reply.latestVersion = normaliseVersion (p.getValue (key::latestVersion));
        s.reply.downloadUrl = safeHttpsUrl (p.getValue (key::downloadUrl));
        s.reply.downloadUrlMac = safeHttpsUrl (p.getValue (key::downloadUrlMac));
        s.reply.notesUrl = safeHttpsUrl (p.getValue (key::notesUrl));
        s.reply.message = decodeMessage (p.getValue (key::message));
        s.repliedAt = timeValue (p, key::repliedAt);
        s.checksOff = p.containsKey (key::updateCheck) && p.getValue (key::updateCheck).trim() == "0";
        return s;
    }
}

//==============================================================================
Settings::Settings (juce::File f)
    : file (std::move (f))
{
}

juce::File Settings::defaultFile()
{
    auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);

   #if JUCE_MAC
    base = base.getChildFile ("Application Support");
   #endif

    // Beside the user presets (presets/PresetManager.cpp): <app data>/Anymeans/LufsMaxx/.
    return base.getChildFile ("Anymeans").getChildFile ("LufsMaxx").getChildFile ("Settings.xml");
}

juce::String Settings::lockName()
{
   #if JUCE_LINUX || JUCE_BSD
    return "AnymeansLufsMaxxSettings-" + juce::String ((int) getuid());
   #else
    return "AnymeansLufsMaxxSettings";
   #endif
}

bool Settings::withFile (const std::function<bool (juce::PropertiesFile&)>& change) const
{
    // One of each for every Settings object in the process (see the class comment).
    static std::timed_mutex threadLock;
    static juce::InterProcessLock processLock (lockName());

    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds (lockWaitMs);

    if (! threadLock.try_lock_until (deadline))
        return false;

    const std::unique_lock<std::timed_mutex> threadHeld (threadLock, std::adopt_lock);
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds> (deadline - Clock::now()).count();

    if (! processLock.enter ((int) juce::jmax<decltype (remaining)> (0, remaining)))
        return false;

    const juce::ScopeGuard processHeld { [] { processLock.exit(); } };

    if (file.isDirectory() || (file.existsAsFile() && ! file.hasReadAccess()))
        return false;

    if (file.existsAsFile() && file.getSize() > maxFileBytes && ! file.deleteFile())
        return false;

    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    options.millisecondsBeforeSaving = -1;   // only the explicit save() below writes
    options.ignoreCaseOfKeyNames = false;
    options.processLock = nullptr;           // the lock above is held: it never takes one of its own

    // Destroyed before the locks are released (declared after them).
    juce::PropertiesFile properties (file, options);

    if (! change (properties))
    {
        properties.setNeedsToBeSaved (false);   // its destructor writes nothing
        return true;
    }

    if (! properties.save())
    {
        properties.setNeedsToBeSaved (false);   // and does not try again while the locks are held
        return false;
    }

    return true;
}

//==============================================================================
std::optional<Settings::Stored> Settings::read() const
{
    std::optional<Stored> stored;

    const auto ok = withFile ([&stored] (juce::PropertiesFile& p)
    {
        stored = readStored (p);
        return false;
    });

    return ok ? stored : std::nullopt;
}

Settings::Claim Settings::claimCheck (juce::int64 now, std::optional<bool> checkOnHere) const
{
    Claim claim;
    auto wanted = false;

    const auto ok = withFile ([&] (juce::PropertiesFile& p)
    {
        claim.stored = readStored (p);
        claim.fileRead = true;
        claim.previousCheckedAt = claim.stored.checkedAt;

        const auto on = checkOnHere.value_or (! claim.stored.checksOff);

        if (! on || ! isDue (claim.stored.checkedAt, now))
            return false;

        p.setValue (key::checkedAt, juce::String (now));
        wanted = true;
        return true;
    });

    claim.claimed = ok && wanted;

    if (claim.claimed)
        claim.stored.checkedAt = now;

    return claim;
}

bool Settings::releaseClaim (juce::int64 claimedAt, juce::int64 previous) const
{
    return withFile ([=] (juce::PropertiesFile& p)
    {
        if (timeValue (p, key::checkedAt) != claimedAt)
            return false;   // another process has claimed a check since: leave it

        if (previous > 0)
            p.setValue (key::checkedAt, juce::String (previous));
        else
            p.removeValue (key::checkedAt);

        return true;
    });
}

bool Settings::storeReply (const Reply& reply, juce::int64 now) const
{
    return withFile ([&] (juce::PropertiesFile& p)
    {
        // Base64: PropertiesFile stores a value that parses as XML as an element, and a message
        // such as "<b>New</b> build out" would read back cut short.
        const auto message = cleanMessage (reply.message);

        p.setValue (key::latestVersion, normaliseVersion (reply.latestVersion));
        p.setValue (key::downloadUrl, safeHttpsUrl (reply.downloadUrl));
        p.setValue (key::downloadUrlMac, safeHttpsUrl (reply.downloadUrlMac));
        p.setValue (key::notesUrl, safeHttpsUrl (reply.notesUrl));
        p.setValue (key::message, message.isEmpty() ? juce::String() : juce::Base64::toBase64 (message));
        p.setValue (key::repliedAt, juce::String (now));
        return true;
    });
}

bool Settings::storeDismissed (const juce::StringArray& versions) const
{
    return withFile ([&] (juce::PropertiesFile& p)
    {
        auto list = readDismissed (p);

        for (const auto& version : versions)
        {
            const auto v = normaliseVersion (version);

            if (v.isNotEmpty())
            {
                removeVersion (list, v);
                list.add (v);
            }
        }

        while (list.size() > maxDismissedVersions)
            list.remove (0);

        if (list.isEmpty())
            return false;   // nothing to record

        p.setValue (key::dismissedVersions, list.joinIntoString (" "));
        p.setValue (key::dismissedVersion, list[list.size() - 1]);
        return true;
    });
}

bool Settings::storeCheckOn (bool on) const
{
    return withFile ([on] (juce::PropertiesFile& p)
    {
        p.setValue (key::updateCheck, on ? "1" : "0");
        return true;
    });
}

} // namespace update
