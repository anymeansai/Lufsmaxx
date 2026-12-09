#include "HttpTransport.h"

#include <mutex>

namespace activation
{

namespace
{
    constexpr size_t maxBodyBytes = 64 * 1024;   // the store's replies are a few hundred bytes

    class JuceHttpTransport final : public HttpTransport
    {
    public:
        HttpResponse post (const juce::String& url, const juce::String& jsonBody, int timeoutMs) override
        {
            juce::WebInputStream stream (juce::URL (url).withPOSTData (jsonBody), true);
            stream.withExtraHeaders ("Content-Type: application/json\r\nAccept: application/json")
                  .withConnectionTimeout (timeoutMs);

            {
                const std::scoped_lock lock (mutex);

                if (cancelled)
                    return {};

                active = &stream;
            }

            const juce::ScopeGuard forget { [this]
            {
                const std::scoped_lock lock (mutex);
                active = nullptr;
            } };

            HttpResponse response;

            if (! stream.connect (nullptr))
                return response;

            const auto status = stream.getStatusCode();

            if (status <= 0)
                return response;

            juce::MemoryBlock body;
            stream.readIntoMemoryBlock (body, (std::ptrdiff_t) maxBodyBytes);

            const std::scoped_lock lock (mutex);

            if (cancelled)
                return response;

            response.reached = true;
            response.status = status;
            response.body = body.toString();
            return response;
        }

        // Kept apart from post() on purpose: the licence path stays exactly as it was.
        HttpResponse get (const juce::String& url, int timeoutMs) override
        {
            juce::WebInputStream stream (juce::URL (url), false);
            stream.withExtraHeaders ("Accept: application/json\r\nUser-Agent: LufsMaxx")
                  .withConnectionTimeout (timeoutMs)
                  .withNumRedirectsToFollow (0);

            {
                const std::scoped_lock lock (mutex);

                if (cancelled)
                    return {};

                active = &stream;
            }

            const juce::ScopeGuard forget { [this]
            {
                const std::scoped_lock lock (mutex);
                active = nullptr;
            } };

            HttpResponse response;

            if (! stream.connect (nullptr))
                return response;

            const auto status = stream.getStatusCode();

            if (status <= 0)
                return response;

            juce::MemoryBlock body;
            stream.readIntoMemoryBlock (body, (std::ptrdiff_t) maxBodyBytes);

            const std::scoped_lock lock (mutex);

            if (cancelled)
                return response;

            response.reached = true;
            response.status = status;
            response.body = body.toString();
            return response;
        }

        void cancel() override
        {
            const std::scoped_lock lock (mutex);
            cancelled = true;

            if (active != nullptr)
                active->cancel();
        }

    private:
        std::mutex mutex;
        juce::WebInputStream* active = nullptr;
        bool cancelled = false;
    };
}

std::unique_ptr<HttpTransport> createJuceHttpTransport()
{
    return std::make_unique<JuceHttpTransport>();
}

} // namespace activation
