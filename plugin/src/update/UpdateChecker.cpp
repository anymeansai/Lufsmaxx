#include "UpdateChecker.h"

#include <atomic>
#include <utility>

namespace update
{

/** One run, on its own thread. It is the only code that touches the network. */
class Checker::Job final : public juce::Thread
{
public:
    using Deliver = std::function<void (std::function<void()>)>;

    Job (const Settings& s, juce::String urlIn, int timeout, juce::int64 nowIn,
         std::unique_ptr<activation::HttpTransport> t, Deliver d, juce::WeakReference<Checker> owner)
        : juce::Thread ("LufsMaxx update check"),
          settings (s), url (std::move (urlIn)), timeoutMs (timeout), now (nowIn),
          transport (std::move (t)), deliver (std::move (d)), weakOwner (std::move (owner))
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
        Outcome outcome;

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
            const auto claim = settings.claimCheck (now);
            outcome.fileRead = claim.fileRead;
            outcome.stored = claim.stored;

            // No record, no request: a folder that cannot be written never turns into a request
            // on every open.
            if (claim.claimed)
            {
                report (outcome, false);   // a cached notice shows now, not after the request

                if (stopping)
                {
                    settings.releaseClaim (now, claim.previousCheckedAt);   // nothing was sent: today's check is not used up
                    outcome.stopped = true;
                    report (outcome, true);
                    return;
                }

                // From here on the attempt stays recorded, even if the request is cancelled.
                const auto response = transport->get (url, timeoutMs);

                if (response.reached && response.status >= 200 && response.status < 300)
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
    std::atomic<bool> stopping { false };
};

//==============================================================================
/** Writes one dismissed version to the settings file, so the message thread never waits for the
    file or its lock. */
class Checker::DismissWrite final : public juce::Thread
{
public:
    DismissWrite (const Settings& s, juce::String v)
        : juce::Thread ("LufsMaxx update dismissal"), settings (s), version (std::move (v))
    {
    }

    ~DismissWrite() override
    {
        stopThread (-1);   // a write ends on its own: at most the lock wait plus a small write
    }

    void run() override
    {
        settings.storeDismissed (version);
    }

private:
    const Settings settings;
    const juce::String version;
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

    dismissWrite.reset();      // waits for a dismissal still being written
}

void Checker::editorOpened()
{
    JUCE_ASSERT_MESSAGE_THREAD

    ++openEditors;

    if (! config.enabled || isBusy())
        return;

    startTimer (juce::jmax (1, config.startDelayMs));
}

void Checker::editorClosed()
{
    JUCE_ASSERT_MESSAGE_THREAD

    openEditors = juce::jmax (0, openEditors - 1);

    if (openEditors > 0)
        return;

    if (job == nullptr)
        stopTimer();                 // still in its start delay: never started
    else
        job->stopBeforeRequest();    // a request already sent runs on (the watchdog still watches it)
}

void Checker::timerCallback()
{
    if (job == nullptr)   // the start delay is over
    {
        stopTimer();
        startJob();
        return;
    }

    // The watchdog: a request still running well after its own time-out is cancelled.
    const auto elapsed = juce::Time::getMillisecondCounter() - jobStartedMs;

    if (! watchdogFired && elapsed > (juce::uint32) (config.timeoutMs + watchdogMarginMs))
    {
        job->cancelRequest();
        watchdogFired = true;
    }
}

void Checker::startJob()
{
    auto transport = config.makeTransport != nullptr ? config.makeTransport() : nullptr;   // nullptr: the run only reads
    const auto now = config.now != nullptr ? config.now() : juce::Time::currentTimeMillis();

    job = std::make_unique<Job> (settings, config.url, config.timeoutMs, now, std::move (transport),
                                 deliver, juce::WeakReference<Checker> (this));

    if (! job->startThread())
    {
        job.reset();   // no thread, no run; the next editor open tries again
        return;
    }

    jobStartedMs = juce::Time::getMillisecondCounter();
    watchdogFired = false;
    startTimer (250);
}

void Checker::show (const Outcome& outcome)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (outcome.fileRead)
        stored = outcome.stored;

    refreshNotice();
}

void Checker::finish (const Outcome& outcome)
{
    JUCE_ASSERT_MESSAGE_THREAD

    stopTimer();
    job.reset();   // the thread has posted this as its last act; this only waits for it to end

    show (outcome);

    // Stopped because the last editor closed, and an editor has opened since: check after all.
    if (outcome.stopped && openEditors > 0 && config.enabled)
        startTimer (juce::jmax (1, config.startDelayMs));
}

void Checker::refreshNotice()
{
    std::optional<Notice> next;

    if (! stored.checksOff)
    {
        next = noticeFor (stored.reply, config.currentVersion, stored.dismissedVersion, config.platform, config.productName);

        // Dismissed in this process: hidden even while the file says otherwise (a run that read
        // it before the dismissal was written, or a write that failed).
        if (next.has_value() && compareVersions (next->version, dismissedHere).value_or (1) == 0)
            next.reset();
    }

    if (next != notice)
    {
        notice = next;
        listeners.call ([] (Listener& l) { l.updateNoticeChanged(); });
    }
}

void Checker::dismiss (juce::String version)
{
    JUCE_ASSERT_MESSAGE_THREAD

    dismissedHere = normaliseVersion (version);
    refreshNotice();   // every editor hides it now

    if (! config.enabled || dismissedHere.isEmpty())
        return;

    // One write at a time, in order. An earlier one ended long ago (a notice for another version
    // needs a run in between), so this reset does not wait.
    dismissWrite.reset();
    dismissWrite = std::make_unique<DismissWrite> (settings, dismissedHere);

    if (! dismissWrite->startThread())
        dismissWrite.reset();   // silent, like a failed write
}

bool Checker::isWritingDismissal() const
{
    return dismissWrite != nullptr && dismissWrite->isThreadRunning();
}

} // namespace update
