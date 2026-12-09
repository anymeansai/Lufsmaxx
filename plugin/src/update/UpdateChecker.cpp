#include "UpdateChecker.h"

#include <mutex>
#include <utility>

namespace update
{

/** One run, on its own thread. It is the only code that touches the network. */
class Checker::Job final : public juce::Thread
{
public:
    using Deliver = std::function<void (std::function<void()>)>;

    Job (const Settings& s, juce::String urlIn, int timeout, juce::int64 nowIn,
         std::unique_ptr<activation::HttpTransport> t, Deliver d, juce::WeakReference<Checker> owner,
         std::shared_ptr<std::atomic<int>> switchNowIn, std::function<void (Pause)> pauseIn, Outcome startIn)
        : juce::Thread ("LufsMaxx update check"),
          settings (s), url (std::move (urlIn)), timeoutMs (timeout), now (nowIn),
          transport (std::move (t)), deliver (std::move (d)), weakOwner (std::move (owner)),
          switchNow (std::move (switchNowIn)), pause (std::move (pauseIn)), start (std::move (startIn))
    {
    }

    ~Job() override
    {
        stopThread (-1);   // the owner has cancelled first, so this lasts only until get() returns
    }

    /** Any thread. A run that has not sent its request yet sends none (and gives the claim back). */
    void stopBeforeRequest() noexcept   { stopping = true; }

    /** Any thread. Cancels the request, if one is running (the claim stays: it was sent). */
    void cancelRequest()
    {
        if (transport != nullptr)
            transport->cancel();
    }

    void run() override
    {
        if (pause != nullptr)
            pause (Pause::jobStart);

        auto outcome = start;

        if (transport == nullptr)   // a run without a transport only reads
        {
            if (const auto s = settings.read())
            {
                outcome.fileRead = true;
                outcome.stored = *s;
            }
        }
        else
        {
            // This process's newest switch choice, read now (not when the run started): one made
            // since, and not yet in the file, still decides.
            const auto here = switchNow->load();
            const auto claim = settings.claimCheck (now, here < 0 ? std::nullopt : std::optional<bool> (here == 1));
            outcome.fileRead = claim.fileRead;
            outcome.stored = claim.stored;

            // Not due because another process claimed the check moments ago, and its reply is not
            // in yet (a slow store): read the file again once that request must have ended, so
            // this process shows the reply too. A read only: no request.
            const auto on = here < 0 ? ! claim.stored.checksOff : here == 1;
            const auto sinceClaim = now - claim.stored.checkedAt;
            const auto waitFor = (juce::int64) timeoutMs + followUpMarginMs;

            if (claim.fileRead && ! claim.claimed && on && claim.stored.checkedAt > 0
                && claim.stored.repliedAt < claim.stored.checkedAt && sinceClaim >= 0 && sinceClaim < waitFor)
                outcome.followUpInMs = (int) juce::jmax<juce::int64> (watchdogTickMs, waitFor - sinceClaim);

            // No record, no request: a folder that cannot be written never turns into a request
            // on every open.
            if (claim.claimed)
            {
                report (outcome, false);   // a cached notice shows now, not after the request

                if (pause != nullptr)
                    pause (Pause::beforeRequest);

                if (stopping)
                {
                    settings.releaseClaim (now, claim.previousCheckedAt);   // nothing was sent: today's check is not used up
                    outcome.stopped = true;
                    report (outcome, true);
                    return;
                }

                // From here on the attempt stays recorded, even if the request is cancelled. The
                // transport's own time-out is a little shorter than the watchdog's, so it normally
                // ends a request that hangs; the watchdog ends one that trickles in.
                const auto response = transport->get (url, juce::jmax (timeoutMs / 2, timeoutMs - transportMarginMs));

                if (response.reached && response.status == 200)   // anything else, 2xx included, is a failure
                {
                    if (const auto reply = parseReply (response.body))
                    {
                        settings.storeReply (*reply, now);   // a failure: shown anyway, not cached
                        outcome.stored.reply = *reply;
                        outcome.stored.repliedAt = now;
                    }
                }
            }
        }

        report (outcome, true);
    }

private:
    /** Hands `outcome` to the checker on the message thread, if it still exists. The last report
        is the run's last act. */
    void report (const Outcome& outcome, bool last)
    {
        deliver ([weak = weakOwner, outcome, last]
        {
            if (auto* checker = weak.get())
            {
                if (last)
                    checker->finish (outcome);
                else
                    checker->show (outcome);
            }
        });
    }

    const Settings settings;
    const juce::String url;
    const int timeoutMs;
    const juce::int64 now;
    const std::unique_ptr<activation::HttpTransport> transport;
    const Deliver deliver;
    const juce::WeakReference<Checker> weakOwner;
    const std::shared_ptr<std::atomic<int>> switchNow;
    const std::function<void (Pause)> pause;
    const Outcome start;
    std::atomic<bool> stopping { false };
};

//==============================================================================
/** Writes dismissed versions and switch choices to the user settings file, so the message thread
    never waits for the file or its lock. One thread for the checker's whole life: post() merges
    what it is given into what is still pending (every dismissal kept, in order; the newest switch
    choice wins) and never waits. */
class Checker::Writer final : public juce::Thread
{
public:
    using Deliver = std::function<void (std::function<void()>)>;

    Writer (const Settings& s, Deliver d, juce::WeakReference<Checker> owner, std::function<void (Pause)> pauseIn)
        : juce::Thread ("LufsMaxx settings writer"),
          settings (s), deliver (std::move (d)), weakOwner (std::move (owner)), pause (std::move (pauseIn))
    {
    }

    ~Writer() override
    {
        // The loop writes what is still pending before it ends: at most two writes, each at most
        // Settings::lockWaitMs plus one small write.
        signalThreadShouldExit();
        notify();
        stopThread (-1);
    }

    void post (Pending p)
    {
        {
            const std::scoped_lock lock (mutex);
            pending.dismissed.addArray (p.dismissed);

            if (p.checkOn.has_value())
            {
                pending.checkOn = p.checkOn;
                pending.switchSerial = p.switchSerial;
            }
        }

        notify();
    }

    bool isWriting() const
    {
        const std::scoped_lock lock (mutex);
        return busy || hasPending();
    }

    void run() override
    {
        for (;;)
        {
            if (! somethingPending())
            {
                if (threadShouldExit())
                    return;   // only once nothing is left to write

                wait (-1);    // notify() from post() or the destructor
                continue;
            }

            if (pause != nullptr)
                pause (Pause::writerTake);

            Pending taken;

            {
                const std::scoped_lock lock (mutex);
                taken = std::exchange (pending, {});
                busy = true;
            }

            if (! taken.dismissed.isEmpty())
            {
                // A failure is silent: this process still hides them, and the checker posts them
                // again later (dismissWritten).
                const auto ok = settings.storeDismissed (taken.dismissed);

                deliver ([weak = weakOwner, versions = taken.dismissed, ok]
                {
                    if (auto* checker = weak.get())
                        checker->dismissWritten (versions, ok);
                });
            }

            if (taken.checkOn.has_value())
            {
                const auto ok = settings.storeCheckOn (*taken.checkOn);

                deliver ([weak = weakOwner, on = *taken.checkOn, serial = taken.switchSerial, ok]
                {
                    if (auto* checker = weak.get())
                        checker->switchWritten (on, serial, ok);
                });
            }

            const std::scoped_lock lock (mutex);
            busy = false;
        }
    }

private:
    bool hasPending() const noexcept   { return ! pending.dismissed.isEmpty() || pending.checkOn.has_value(); }   // mutex held

    bool somethingPending() const
    {
        const std::scoped_lock lock (mutex);
        return hasPending();
    }

    const Settings settings;
    const Deliver deliver;
    const juce::WeakReference<Checker> weakOwner;
    const std::function<void (Pause)> pause;
    mutable std::mutex mutex;
    Pending pending;     // mutex
    bool busy = false;   // mutex: taken and being written
};

//==============================================================================
Checker::Checker (Config c)
    : config (std::move (c)), settings (config.settingsFile)
{
    deliver = config.deliver != nullptr ? config.deliver
                                        : Job::Deliver ([] (std::function<void()> f) { juce::MessageManager::callAsync (std::move (f)); });
}

Checker::~Checker()
{
    JUCE_ASSERT_MESSAGE_THREAD

    masterReference.clear();   // a result still on its way to the message thread is dropped
    stopTimer();

    if (job != nullptr)
    {
        job->stopBeforeRequest();
        job->cancelRequest();
        job.reset();           // waits for the thread, which returns quickly once cancelled
    }

    // The user's choice and dismissals get one last try if their write failed (a failed write
    // had a writer).
    if (writer != nullptr)
    {
        Pending last;
        last.dismissed = dismissUnsaved;

        if (switchUnsaved && switchHere.has_value())
        {
            last.checkOn = switchHere;
            last.switchSerial = switchSerial;
        }

        if (! last.dismissed.isEmpty() || last.checkOn.has_value())
            writer->post (std::move (last));
    }

    writer.reset();            // writes what is pending, then ends
}

void Checker::editorOpened()
{
    JUCE_ASSERT_MESSAGE_THREAD

    ++openEditors;

    if (! config.enabled)
        return;

    retryWrites();

    if (isBusy())
    {
        // A read-only run (the switch was off, or the panel asked to reread) makes no request:
        // the check this open asks for follows it.
        if (job != nullptr && jobReadOnly)
            runAgain = true;

        return;
    }

    // Also while the switch is off: startJob() then makes a run that only reads the file, so a
    // switch another process turned on is seen when an editor opens.
    startTimer (juce::jmax (1, config.startDelayMs));
}

void Checker::editorClosed()
{
    JUCE_ASSERT_MESSAGE_THREAD

    openEditors = juce::jmax (0, openEditors - 1);

    if (openEditors > 0)
        return;

    if (job == nullptr)
    {
        stopTimer();                 // still in its start delay (or waiting to read): never started
        nextRunReadOnly = false;
    }
    else
    {
        job->stopBeforeRequest();    // a request already sent runs on (the watchdog still watches it)
    }
}

void Checker::timerCallback()
{
    if (job == nullptr)   // the start delay is over (or the wait for another process's reply)
    {
        stopTimer();
        startJob (std::exchange (nextRunReadOnly, false));
        return;
    }

    // The watchdog: a request still running at its time-out is cancelled, so no request lasts
    // much longer than timeoutMs (one tick, and on Linux JUCE's curl loop takes up to a second
    // to see the cancel).
    const auto elapsed = juce::Time::getMillisecondCounter() - jobStartedMs;

    if (! watchdogFired && elapsed >= (juce::uint32) config.timeoutMs)
    {
        job->cancelRequest();
        watchdogFired = true;
    }
}

void Checker::startJob (bool readOnly)
{
    // Switched off: no transport at all, so the run can only read the file.
    auto transport = ! readOnly && isCheckOn() && config.makeTransport != nullptr ? config.makeTransport() : nullptr;
    const auto now = config.now != nullptr ? config.now() : juce::Time::currentTimeMillis();

    Outcome start;
    start.readOnly = transport == nullptr;
    start.serialAtStart = switchSerial;
    start.localAtStart = switchHere.has_value();
    start.onAtStart = isCheckOn();

    jobReadOnly = start.readOnly;
    job = std::make_unique<Job> (settings, config.url, config.timeoutMs, now, std::move (transport),
                                 deliver, juce::WeakReference<Checker> (this), switchNow, config.pauseForTests, start);

    if (! job->startThread())
    {
        job.reset();   // no thread, no run; the next editor open tries again
        return;
    }

    jobStartedMs = juce::Time::getMillisecondCounter();
    watchdogFired = false;
    startTimer (watchdogTickMs);
}

void Checker::show (const Outcome& outcome)
{
    JUCE_ASSERT_MESSAGE_THREAD

    const auto wasOn = isCheckOn();

    if (outcome.fileRead)
    {
        const auto checksOffBefore = stored.checksOff;
        stored = outcome.stored;

        // The file's switch counts only if the run started after this process's last choice was
        // confirmed in the file, and no choice was made since: a run that read the file before
        // this process's switch write must not turn the switch back.
        if (outcome.localAtStart || outcome.serialAtStart != switchSerial)
            stored.checksOff = checksOffBefore;
    }

    refreshNotice();
    tellSwitchChanged (wasOn);
}

void Checker::finish (const Outcome& outcome)
{
    JUCE_ASSERT_MESSAGE_THREAD

    stopTimer();
    job.reset();   // the thread has posted this as its last act; this only waits for it to end

    show (outcome);

    // Stopped because the last editor closed, the switch went on while this run was busy, an
    // editor opened during a read-only run, the panel read the file during the start delay, or a
    // read-only run found the switch turned on by another process: check after all, if an
    // editor is open and the check is on.
    const auto foundOn = outcome.readOnly && ! outcome.onAtStart && isCheckOn();
    const auto again = outcome.stopped || runAgain || foundOn;
    runAgain = false;

    if (openEditors == 0 || ! config.enabled || ! isCheckOn())
        return;

    if (again)
    {
        startTimer (juce::jmax (1, config.startDelayMs));
    }
    else if (outcome.followUpInMs > 0)
    {
        nextRunReadOnly = true;   // another process's request is under way: read its reply then
        startTimer (outcome.followUpInMs);
    }
}

void Checker::refreshNotice()
{
    std::optional<Notice> next;

    if (isCheckOn())
    {
        // Dismissed in this process: hidden even while the file says otherwise (a run that read
        // it before the dismissal was written, or a write that failed).
        auto dismissed = stored.dismissedVersions;
        dismissed.addArray (dismissedHere);
        next = noticeFor (stored.reply, config.currentVersion, dismissed, config.platform, config.productName);
    }

    if (next != notice)
    {
        notice = next;
        listeners.call ([] (Listener& l) { l.updateNoticeChanged(); });
    }
}

void Checker::tellSwitchChanged (bool wasOn)
{
    if (isCheckOn() != wasOn)
        listeners.call ([] (Listener& l) { l.updateSwitchChanged(); });
}

void Checker::dismiss (juce::String version)
{
    JUCE_ASSERT_MESSAGE_THREAD

    const auto v = normaliseVersion (version);

    if (v.isNotEmpty() && ! isDismissed (v, dismissedHere))
        dismissedHere.add (v);

    refreshNotice();   // every editor hides it now

    if (! config.enabled || v.isEmpty())
        return;

    retryWrites();
    post ({ { v }, std::nullopt, 0 });
}

void Checker::setCheckOn (bool on)
{
    JUCE_ASSERT_MESSAGE_THREAD

    const auto was = isCheckOn();

    ++switchSerial;
    switchHere = on;
    switchNow->store (on ? 1 : 0);
    switchUnsaved = false;

    if (config.enabled)
    {
        retryWrites();
        post ({ {}, on, switchSerial });
    }

    if (! on)
    {
        runAgain = false;

        if (job == nullptr && isTimerRunning())
        {
            stopTimer();                 // the start delay ends with no run
            nextRunReadOnly = false;
        }
        else if (job != nullptr)
            job->stopBeforeRequest();    // a request already sent is left to finish; its reply is stored, not shown
    }
    else if (openEditors > 0 && config.enabled)
    {
        if (! isBusy())
            startTimer (juce::jmax (1, config.startDelayMs));
        else
            runAgain = true;
    }

    refreshNotice();
    tellSwitchChanged (was);
}

void Checker::reread()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (! config.enabled)
        return;

    retryWrites();

    if (job != nullptr)
        return;   // a run that is going reads the file anyway

    // Still in the start delay: read now, not when it ends (until a run has read the file, the
    // switch shows the default, on). The run the delay was for follows this one (finish()).
    // Waiting to read another process's reply: this read is that read.
    const auto delayed = isTimerRunning();
    const auto checkAfter = delayed && ! nextRunReadOnly;

    stopTimer();
    nextRunReadOnly = false;
    runAgain = runAgain || checkAfter;

    startJob (true);   // whatever the switch says: opening the panel never sends a request

    if (job == nullptr && checkAfter)
        startTimer (juce::jmax (1, config.startDelayMs));   // no thread: the delayed run stays
}

void Checker::post (Pending p)
{
    if (writer == nullptr)
    {
        writer = std::make_unique<Writer> (settings, deliver, juce::WeakReference<Checker> (this), config.pauseForTests);

        if (! writer->startThread())
        {
            writer.reset();   // silent, like a failed write
            return;
        }
    }

    writer->post (std::move (p));
}

void Checker::retryWrites()
{
    Pending again;

    if (! dismissUnsaved.isEmpty())
    {
        again.dismissed = std::exchange (dismissUnsaved, {});   // set again if this write fails too
    }

    if (switchUnsaved && switchHere.has_value())
    {
        switchUnsaved = false;   // set again if this write fails too
        again.checkOn = switchHere;
        again.switchSerial = switchSerial;
    }

    if (! again.dismissed.isEmpty() || again.checkOn.has_value())
        post (std::move (again));
}

void Checker::dismissWritten (const juce::StringArray& versions, bool ok)
{
    JUCE_ASSERT_MESSAGE_THREAD

    for (const auto& v : versions)
    {
        if (ok)
            dismissUnsaved.removeString (v);
        else if (! dismissUnsaved.contains (v))
            dismissUnsaved.add (v);   // posted again at the next open, reread, dismissal or switch change
    }
}

void Checker::switchWritten (bool on, int serial, bool ok)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (serial != switchSerial)
        return;   // a newer choice is on its way

    if (! ok)
    {
        switchUnsaved = true;   // switchHere stays: this process keeps the choice
        return;
    }

    // From now on reads follow the file, so another process can change the switch.
    const auto wasOn = isCheckOn();
    stored.checksOff = ! on;
    switchHere.reset();
    switchNow->store (-1);
    switchUnsaved = false;
    refreshNotice();
    tellSwitchChanged (wasOn);
}

bool Checker::isWriting() const
{
    return writer != nullptr && writer->isWriting();
}

} // namespace update
