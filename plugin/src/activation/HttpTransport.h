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

/** The one thing LicenceManager needs from the network: POST a JSON body and wait for the reply.
    The plug-in uses createJuceHttpTransport(); tests supply their own. */
class HttpTransport
{
public:
    virtual ~HttpTransport() = default;

    /** Sends `jsonBody` to `url` as an HTTP POST with Content-Type application/json and waits
        for the reply, at most about `timeoutMs`. Called on a background thread, one request at
        a time. Never throws. */
    virtual HttpResponse post (const juce::String& url, const juce::String& jsonBody, int timeoutMs) = 0;

    /** Called from another thread while post() may be running: post() should give up and return
        soon (with reached = false), and later calls should fail at once. Used only when the
        LicenceManager is being destroyed. */
    virtual void cancel() {}
};

/** The real transport, on juce::URL / juce::WebInputStream. */
std::unique_ptr<HttpTransport> createJuceHttpTransport();

} // namespace activation
