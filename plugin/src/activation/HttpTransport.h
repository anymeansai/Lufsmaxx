#pragma once

#include <memory>

#include <juce_core/juce_core.h>

namespace activation
{

/** What came back from an HTTP request. */
struct HttpResponse
{
    bool reached = false;    ///< false: no HTTP reply at all (no network, DNS, TLS, time-out, cancelled)
    int status = 0;          ///< HTTP status code when reached
    juce::String body;       ///< reply body (the first 64 kB at most)
};

/** The two things the plug-in needs from the network: POST a JSON body (licence activation) and
    GET a small JSON reply (update check). The plug-in uses createJuceHttpTransport(); tests
    supply their own. */
class HttpTransport
{
public:
    virtual ~HttpTransport() = default;

    /** Sends `jsonBody` to `url` as an HTTP POST with Content-Type application/json and waits
        for the reply, at most about `timeoutMs`. Called on a background thread, one request at
        a time. Never throws. */
    virtual HttpResponse post (const juce::String& url, const juce::String& jsonBody, int timeoutMs) = 0;

    /** Sends an HTTP GET to `url` and waits for the reply, at most about `timeoutMs`. Headers:
        Accept: application/json and User-Agent: LufsMaxx (so the platform's default, which names
        the host app and the system, is not sent). No body; redirects are not followed (a 3xx
        comes back as its status). Same threading and cancel rules as post(). The update check
        uses it; the default does nothing and reports no reply. */
    virtual HttpResponse get (const juce::String& url, int timeoutMs)
    {
        juce::ignoreUnused (url, timeoutMs);
        return {};
    }

    /** Called from another thread while post() or get() may be running: it should give up and
        return soon (with reached = false), and later calls should fail at once. Used when the
        LicenceManager or the update checker is being destroyed, and by the update checker's
        watchdog. */
    virtual void cancel() {}
};

/** The real transport, on juce::URL / juce::WebInputStream. */
std::unique_ptr<HttpTransport> createJuceHttpTransport();

} // namespace activation
