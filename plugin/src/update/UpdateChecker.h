#pragma once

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
    add nothing. A run, on a background thread: reads the settings file; if a check is due
    (isDue), the user has not turned checks off, and the attempt time could be recorded (the
    claim), it reports what the file holds (so a cached notice shows without waiting for the
    network) and sends one GET; a good reply is cached in the file. Every run then reports what
    the file holds back on the message thread, which becomes the notice (or none). Failures of
    any kind (offline, time-out, HTTP error, bad JSON, ok false) leave the cached reply and show
    nothing new; a file that could not be read leaves the current notice as it is. A request is
    cancelled if it is still running timeoutMs + watchdogMarginMs after it started.

    Once the GET has been sent, the day's check is used up, whatever happens to the request: at
    most one request a day, however briefly editors stay open. Only a run stopped before its
    request went out (the last editor closed, or the checker went) gives the claim back.

    Message thread only. Nothing here waits for the network or the settings file on the message
    thread, except the destructor: it cancels a running request and waits for the run (and a
    dismissal being written) to end, which the plug-in does only when it is unloaded. On Linux
    that can take up to about a second (JUCE's curl loop sees a cancel about once a second);
    elsewhere it is quick. A result still on its way is dropped. */
class Checker : private juce::Timer
{
public:
    struct Config
    {
        bool enabled = true;          // false: never reads the file, never connects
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

        int startDelayMs = update::startDelayMs;
        int timeoutMs = update::requestTimeoutMs;
    };

    struct Listener
    {
        virtual ~Listener() = default;
        virtual void updateNoticeChanged() = 0;   // message thread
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

    /** What the editors show now; nothing when there is no update (or it was dismissed). */
    const std::optional<Notice>& getNotice() const noexcept   { return notice; }

    /** The user dismissed `version`: the notice goes from every editor at once, and the version
        is written to the settings file on a background thread, so no process shows it again (a
        failed write is silent: this process still never shows it). `version` is taken by value:
        the call makes every editor drop its notice, and the caller's string may live in one of
        them. */
    void dismiss (juce::String version);

    /** A run is scheduled or going (tests). */
    bool isBusy() const noexcept   { return job != nullptr || isTimerRunning(); }

    /** A dismissal is still being written (tests). */
    bool isWritingDismissal() const;

    void addListener (Listener* l)      { listeners.add (l); }
    void removeListener (Listener* l)   { listeners.remove (l); }

private:
    class Job;            // juce::Thread: one run
    class DismissWrite;   // juce::Thread: writes one dismissal

    struct Outcome
    {
        bool fileRead = false;   // false: keep the previous `stored`
        Settings::Stored stored;
        bool stopped = false;    // stopped before its request (the claim given back)
    };

    void timerCallback() override;    // the start delay, then the watchdog every 250 ms
    void startJob();
    void show (const Outcome&);       // delivered from the Job before its request
    void finish (const Outcome&);     // the Job's last report
    void refreshNotice();             // notice from stored + dismissedHere; tells listeners if it changed

    const Config config;
    const Settings settings;
    std::function<void (std::function<void()>)> deliver;
    std::unique_ptr<DismissWrite> dismissWrite;   // declared before job: destroyed after it
    std::unique_ptr<Job> job;
    int openEditors = 0;
    juce::uint32 jobStartedMs = 0;
    bool watchdogFired = false;
    Settings::Stored stored;          // the last report
    juce::String dismissedHere;       // dismissed in this process (wins until the file agrees)
    std::optional<Notice> notice;
    juce::ListenerList<Listener> listeners;

    JUCE_DECLARE_WEAK_REFERENCEABLE (Checker)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Checker)
};

} // namespace update
