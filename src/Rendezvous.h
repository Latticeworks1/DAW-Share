#pragma once
#include <juce_core/juce_core.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

// Runs one exchange with the code server on its own thread. stop() cancels the request in flight and joins.
class Rendezvous
{
public:
    struct Response { int status = 0; juce::String body; };

    static juce::String server()
    {
        return juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SERVER", DAW_SHARE_SERVER).trimCharactersAtEnd("/");
    }

    ~Rendezvous() { stop(); }

    void start(std::function<void()> job)
    {
        stop();
        stopping = false;
        worker = std::thread(std::move(job));
    }

    void stop()
    {
        stopping = true;
        {
            std::lock_guard<std::mutex> guard(lock);
            if (active != nullptr) active->cancel();
        }
        if (worker.joinable()) worker.join();
    }

    bool stopped() const { return stopping; }

    // Call from the job only. A body makes it a POST.
    Response request(const juce::String& path, const juce::String& body = {})
    {
        juce::URL url(server() + path);
        const bool post = body.isNotEmpty();
        if (post) url = url.withPOSTData(body);
        return fetch(url, post, 35000);
    }

    Response fetch(const juce::URL& url, bool post, int timeoutMs)
    {
        juce::WebInputStream stream(url, post);
        stream.withExtraHeaders("Content-Type: text/plain").withConnectionTimeout(timeoutMs);
        {
            std::lock_guard<std::mutex> guard(lock);
            if (stopping) return {};
            active = &stream;
        }
        Response response;
        if (stream.connect(nullptr))
        {
            response.status = stream.getStatusCode();
            response.body = stream.readEntireStreamAsString();
        }
        std::lock_guard<std::mutex> guard(lock);
        active = nullptr;
        return response;
    }

private:
    std::thread worker;
    std::mutex lock;
    juce::WebInputStream* active = nullptr;
    std::atomic<bool> stopping {false};
};
