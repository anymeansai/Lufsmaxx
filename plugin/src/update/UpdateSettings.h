#pragma once

#include <functional>
#include <optional>

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include "UpdateRules.h"

namespace update
{

/** The user settings file LufsMaxx keeps beside its presets:
    <user application data>/Anymeans/LufsMaxx/Settings.xml (macOS: ~/Library/Application Support/
    Anymeans/LufsMaxx/Settings.xml; Linux ~/.config/...; Windows %APPDATA%\...). A
    juce::PropertiesFile in XML, shared by every instance and every process. It is not the
    activation file: that file's writer replaces its whole record. For now it holds only the
    update check's keys (Settings::key): the user's "Check for updates" switch, the time of the
    last check, the store's last reply and the versions the user dismissed. Other keys are kept as
    they are.

    Every call is a read-modify-write under a process-wide std::timed_mutex and a
    juce::InterProcessLock (lockName()), both taken within one deadline. The mutex
    keeps threads of this process apart (InterProcessLock alone does not: it is re-entrant across
    threads of one process); the lock keeps other processes out. Neither is ever held across a
    network request.

    Any thread. The calls block on file I/O and wait at most lockWaitMs for the locks (the lock
    is held only for a small read or write, so a longer wait means something is wrong: the call
    gives up). The checker makes every call on a background thread of its own. */
class Settings
{
public:
    static constexpr int lockWaitMs = 250;
    static constexpr juce::int64 maxFileBytes = 64 * 1024;   // a bigger file is damaged: replaced

    /** The keys in the file. */
    struct key
    {
        static constexpr const char* checkedAt = "updateCheckedAt";               // ms since 1970, the last attempt
        static constexpr const char* dismissedVersion = "updateDismissedVersion"; // the newest dismissed version (older builds read only this)
        static constexpr const char* dismissedVersions = "updateDismissedVersions"; // up to maxDismissedVersions, space-separated, newest last
        static constexpr const char* latestVersion = "updateLatestVersion";       // normalised, or empty (no release)
        static constexpr const char* downloadUrl = "updateDownloadUrl";           // https URL or empty
        static constexpr const char* downloadUrlMac = "updateDownloadUrlMac";
        static constexpr const char* notesUrl = "updateNotesUrl";
        static constexpr const char* message = "updateMessage";                   // Base64 of the cleaned text (UTF-8)
        static constexpr const char* repliedAt = "updateRepliedAt";               // ms, when the cached reply came
        static constexpr const char* updateCheck = "updateCheck";                 // the user's switch: "0" off; "1", absent or anything else on
    };

    explicit Settings (juce::File file);

    /** <user application data>/Anymeans/LufsMaxx/Settings.xml (under Application Support on macOS). */
    static juce::File defaultFile();

    /** The InterProcessLock's name: "AnymeansLufsMaxxSettings", on Linux with "-<user id>" added
        (JUCE puts that lock in a file in /var/tmp that every user shares; one user's file would
        lock the others out). macOS keeps it per user (a file in ~/Library/Caches). On Windows it
        is a machine-wide mutex (at most a short wait between users), or one per session when the
        global name is refused. */
    static juce::String lockName();

    struct Stored
    {
        juce::int64 checkedAt = 0;          // last attempt (success or not), ms since 1970; 0: never
        juce::StringArray dismissedVersions; // normalised, oldest first; at most maxDismissedVersions
        juce::String dismissedVersion;      // the newest of them, or empty
        Reply reply;                        // last good reply; reply.latestVersion empty: none
        juce::int64 repliedAt = 0;          // when that reply came
        bool checksOff = false;             // the user switched the check off (updateCheck = 0): no request, no notice
    };

    struct Claim
    {
        bool fileRead = false;              // false: the lock wait ran out or the file could not be read; nothing below is valid
        Stored stored;                      // what the file holds (after the claim)
        bool claimed = false;               // true: a check was due and `now` is now recorded as checkedAt
        juce::int64 previousCheckedAt = 0;  // checkedAt before the claim (releaseClaim puts it back)
    };

    /** What the file holds; nothing if it could not be locked or read. */
    std::optional<Stored> read() const;

    /** Reads the file; if a check is due (isDue) and the check is on, records `now` as the last
        attempt. claimed is true only if that write worked. "On" is `checkOnHere` when given (this
        process's newest choice, which may not be in the file yet), else the file's updateCheck.
        Never writes updateCheck (storeCheckOn() is its only writer); stored.checksOff is the
        file's own value. */
    Claim claimCheck (juce::int64 now, std::optional<bool> checkOnHere = std::nullopt) const;

    /** Puts checkedAt back to `previous` (removes it when 0) if it is still `claimedAt`, that is,
        if no other process has claimed a check since. */
    bool releaseClaim (juce::int64 claimedAt, juce::int64 previous) const;

    /** Caches a good reply and the time it came. Never touches the dismissed version or updateCheck. */
    bool storeReply (const Reply&, juce::int64 now) const;

    /** Adds `versions` (in order, newest last) to the dismissed versions in the file, in one
        locked change: the file's list (with an older build's single updateDismissedVersion put
        first), each of `versions` moved to the end (equal versions compared as numbers), the last
        maxDismissedVersions kept. Writes both keys. Adds to what other processes wrote. */
    bool storeDismissed (const juce::StringArray& versions) const;

    /** Sets the user's switch: updateCheck "1" or "0". The only writer of that key. */
    bool storeCheckOn (bool on) const;

    juce::File getFile() const   { return file; }

private:
    /** Takes the process mutex (try_lock_until) and then the InterProcessLock (enter), both within
        lockWaitMs in total. Then opens the file as a fresh PropertiesFile, runs `change`, and
        saves only if `change` returned true (the result is save()'s). Otherwise it marks the
        PropertiesFile as not needing a save (also after a failed save, so its destructor never
        tries again while the locks are held). False if any step failed: the wait ran out, the path
        is a directory, the file exists but cannot be read, or the save failed. A missing file, or
        one that is not valid XML, reads as empty. A file over maxFileBytes is treated as damaged:
        it is deleted and reads as empty. */
    bool withFile (const std::function<bool (juce::PropertiesFile&)>& change) const;

    const juce::File file;
};

} // namespace update
