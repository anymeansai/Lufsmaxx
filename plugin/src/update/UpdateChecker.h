#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include "UpdateRules.h"
#include "UpdateSettings.h"
#include "activation/HttpTransport.h"

namespace update
{

/** Asks the store whether a newer LufsMaxx is out, at most once a day, and tells the editors
    that listen. The plug-in has one per process, shared by every open editor and kept while the
    plug-in is loaded (UpdateUI.h); tests make their own.

    editorOpened() schedules a run startDelayMs later; calls while one is scheduled or running
    add nothing. A run, on a background thread: reads the user settings file; if a check is due
    (isDue), the check is on (isCheckOn()), and the attempt time could be recorded (the claim),
    it reports what the file holds (so a cached notice shows without waiting for the network)
    and sends one GET; a good reply (status 200 only) is cached in the file. Every run then
    reports what the file holds back on the message thread, which becomes the notice (or none).
    Failures of any kind (offline, time-out, any status but 200, bad JSON, ok false) leave the
    cached reply and show nothing new; a file that could not be read leaves the current notice as
    it is. A request is cancelled if it is still running timeoutMs after it started (the
    transport's own time-out is transportMarginMs shorter).

    A run that finds the check not due because another process claimed it moments ago, with no
    reply in the file yet (a slow store), reads the file once more after that process's request
    must have ended (followUpMarginMs after its time-out), so this process shows the reply too.
    That read sends nothing.

    Once the GET has been sent, the day's check is used up, whatever happens to the request: at
    most one request a day, however briefly editors stay open. Only a run stopped before its
    request went out (the last editor closed, the switch went off, or the checker went) gives
    the claim back.

    The user's switch ("Check for updates", setCheckOn()). Off: no run gets a transport, so no
    request is made at all, and the notice goes from every editor at once. A run while off only
    reads the file; if it finds the switch on (another process turned it on), a normal run
    follows. The choice is written to the user settings file by the writer thread, the only code
    that writes updateCheck; until the file is known to hold it, this process's choice wins over
    what runs read there.

    Message thread only. Nothing here waits for the network or the user settings file on the
    message thread, except the destructor: it cancels a running request and waits for the run
    and the writer (which ends after at most two writes of Settings::lockWaitMs plus one small
    write) to end, which the plug-in does only when it is unloaded. On Linux that can take up to
    about a second (JUCE's curl loop sees a cancel about once a second); elsewhere it is quick.
    On Linux (a development platform only) the watchdog's cancel can also block the message
    thread while a DNS lookup hangs: JUCE's curl stream holds the lock that cancel() takes until
    the lookup ends. macOS and Windows streams cancel without that lock. A result still on its
    way is dropped. */
class Checker : private juce::Timer
{
public:
    /** Where a test may hold a run or the writer (Config::pauseForTests). */
    enum class Pause
    {
        jobStart,        ///< first thing in a run, on its thread
        beforeRequest,   ///< after a successful claim, before the run looks at its stop flag
        writerTake       ///< on the writer thread, before it takes what is pending
    };

    struct Config
    {
        bool enabled = true;          // false: never reads or writes the file, never connects
        juce::String url;             // full: versionUrl (base, productId)
        juce::String productName = "LufsMaxx";
        juce::String currentVersion;  // this build
        Platform platform = thisPlatform();
        juce::File settingsFile;

        /** One transport per run. Empty, or returning nullptr: the run only reads the file (no
            claim, no request). */
        std::function<std::unique_ptr<activation::HttpTransport>()> makeTransport;

        std::function<juce::int64()> now = [] { return juce::Time::currentTimeMillis(); };

        /** How a run's result reaches the message thread. Empty: juce::MessageManager::callAsync.
            The plug-in test, which has no message loop, passes a queue it drains itself. */
        std::function<void (std::function<void()>)> deliver;

        /** Tests only (empty in the plug-in): called on the run's or the writer's thread at the
            places Pause names; a test may block in it. */
        std::function<void (Pause)> pauseForTests;

        int startDelayMs = update::startDelayMs;
        int timeoutMs = update::requestTimeoutMs;
    };

    struct Listener
    {
        virtual ~Listener() = default;
        virtual void updateNoticeChanged() = 0;   // message thread
        virtual void updateSwitchChanged() {}     // message thread: isCheckOn() changed
    };

    explicit Checker (Config);
    ~Checker() override;

    /** An editor opened: schedules a run, unless one is scheduled or running already. */
    void editorOpened();

    /** An editor closed. When none is open any more: a run still waiting for its start is not
        started, and a run that has not sent its request sends none (the claim is given back; the
        next editor open checks). A request already sent runs on to its reply or its time-out in
        the background, and a good reply is cached for the next open. Never waits. */
    void editorClosed();

    /** Editors open, as far as this checker knows (tests). */
    int getOpenEditors() const noexcept   { return openEditors; }

    /** What the editors show now; nothing when there is no update (or it was dismissed, or the
        switch is off). */
    const std::optional<Notice>& getNotice() const noexcept   { return notice; }

    /** The user dismissed `version`: the notice goes from every editor at once, and the version
        is added to the dismissed versions in the user settings file by the writer thread, so no
        process shows it again. A failed write is silent: this process still never shows it, and
        the version is written again at the next editor open, reread(), dismissal or switch
        change, and once more when the checker goes. Never waits. `version` is taken by value:
        the call makes every editor drop its notice, and the caller's string may live in one of
        them. */
    void dismiss (juce::String version);

    /** The "Check for updates" switch. */
    bool isCheckOn() const noexcept   { return switchHere.value_or (! stored.checksOff); }

    /** The user turned the switch on or off. Off: a run waiting for its start never starts, a
        run that has not sent its request sends none, and the notice goes at once. On, with an
        editor open: a run follows (after the start delay; after the busy run if there is one).
        The choice is written to the user settings file in the background; a failed write is
        tried again at the next editor open, reread(), dismiss(), switch change, and once more
        when the checker goes. Tells listeners updateSwitchChanged() if isCheckOn() changed. Never
        waits. */
    void setCheckOn (bool on);

    /** The file is known to hold this process's last switch choice (tests). */
    bool isSwitchSaved() const noexcept   { return ! switchHere.has_value(); }

    /** Dismissals whose write failed and that wait to be written again (tests). */
    const juce::StringArray& getUnsavedDismissals() const noexcept   { return dismissUnsaved; }

    /** Reads the user settings file again at once (the About and settings panel opened), so a
        switch another process changed shows. Never sends a request. While a run is going it does
        nothing: that run reads the file anyway. During the start delay it reads at once, and the
        run the delay was for follows this read (one start delay later), if the check is on. */
    void reread();

    /** A run is scheduled or going, or a read of another process's reply is due (tests). */
    bool isBusy() const noexcept   { return job != nullptr || isTimerRunning(); }

    /** A dismissal or a switch choice is waiting or being written (tests). */
    bool isWriting() const;

    void addListener (Listener* l)      { listeners.add (l); }
    void removeListener (Listener* l)   { listeners.remove (l); }

private:
    class Job;      // juce::Thread: one run
    class Writer;   // juce::Thread: writes dismissals and switch choices, for as long as the checker lives

    struct Outcome
    {
        bool fileRead = false;     // false: keep the previous `stored`
        Settings::Stored stored;
        bool stopped = false;      // stopped before its request (the claim given back)
        bool readOnly = false;     // the run had no transport: it could only read
        int serialAtStart = 0;     // switchSerial when the run started
        bool localAtStart = false; // this process had a choice the file was not known to hold
        bool onAtStart = false;    // isCheckOn() when the run started
        int followUpInMs = 0;      // > 0: another process's request is under way; read its reply this much later
    };

    struct Pending
    {
        juce::StringArray dismissed;      // in order, newest last
        std::optional<bool> checkOn;
        int switchSerial = 0;
    };

    void timerCallback() override;    // the start delay (or the wait to read another process's reply), then the watchdog every watchdogTickMs
    void startJob (bool readOnly);
    void show (const Outcome&);       // delivered from the Job before its request
    void finish (const Outcome&);     // the Job's last report
    void refreshNotice();             // notice from stored + dismissedHere + the switch; tells listeners if it changed
    void post (Pending);              // to the writer (made on first use)
    void retryWrites();               // posts this process's switch choice and dismissals again after a failed write
    void switchWritten (bool on, int serial, bool ok);   // the writer's reports
    void dismissWritten (const juce::StringArray& versions, bool ok);
    void tellSwitchChanged (bool wasOn);

    const Config config;
    const Settings settings;
    std::function<void (std::function<void()>)> deliver;
    std::unique_ptr<Writer> writer;   // declared before job: destroyed after it
    std::unique_ptr<Job> job;
    bool jobReadOnly = false;
    int openEditors = 0;
    juce::uint32 jobStartedMs = 0;
    bool watchdogFired = false;
    Settings::Stored stored;          // the last report
    juce::StringArray dismissedHere;  // dismissed in this process (wins until the file agrees)
    juce::StringArray dismissUnsaved; // dismissals whose write failed: written again (retryWrites())
    std::optional<Notice> notice;

    // The switch. switchHere: this process's choice while the file is not known to hold it.
    // switchNow: the same for the run threads (-1 none, 0 off, 1 on), set with it, always.
    std::optional<bool> switchHere;
    std::shared_ptr<std::atomic<int>> switchNow = std::make_shared<std::atomic<int>> (-1);
    int switchSerial = 0;             // counts setCheckOn() calls
    bool switchUnsaved = false;       // the last switch write failed
    bool runAgain = false;            // a run should follow the busy one (the switch went on, an editor opened during a read-only run, or the panel read during the start delay)
    bool nextRunReadOnly = false;     // the timer waits to read another process's reply, not to check

    juce::ListenerList<Listener> listeners;

    JUCE_DECLARE_WEAK_REFERENCEABLE (Checker)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Checker)
};

} // namespace update
