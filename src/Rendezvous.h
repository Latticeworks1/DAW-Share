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

    // Call from the job only. A body makes it a POST; a session says who is asking.
    Response request(const juce::String& path, const juce::String& body = {}, const juce::String& session = {})
    {
        juce::URL url(server() + path);
        const bool post = body.isNotEmpty();
        if (post) url = url.withPOSTData(body);
        return fetch(url, post, 35000, session);
    }

    Response fetch(const juce::URL& url, bool post, int timeoutMs, const juce::String& session = {})
    {
        juce::WebInputStream stream(url, post);
        juce::String headers("Content-Type: text/plain");
        if (session.isNotEmpty()) headers << "\r\nAuthorization: Bearer " << session;
        stream.withExtraHeaders(headers).withConnectionTimeout(timeoutMs);
        Response response;
        run(stream, [&]
        {
            response.status = stream.getStatusCode();
            response.body = stream.readEntireStreamAsString();
        });
        return response;
    }

    // At most limit bytes of a page or picture; empty unless the server says it is there.
    juce::MemoryBlock read(const juce::URL& url, size_t limit)
    {
        juce::WebInputStream stream(url, false);
        stream.withExtraHeaders("User-Agent: Mozilla/5.0 (compatible; link preview)").withConnectionTimeout(8000);
        juce::MemoryBlock data;
        run(stream, [&]
        {
            if (stream.getStatusCode() != 200) return;
            const auto until = juce::Time::getMillisecondCounter() + 15000;
            char part[16384];
            while (data.getSize() < limit && ! stopping && juce::Time::getMillisecondCounter() < until)
            {
                const int got = stream.read(part, (int) juce::jmin(sizeof(part), limit - data.getSize()));
                if (got <= 0) break;
                data.append(part, (size_t) got);
            }
        });
        return data;
    }

private:
    void run(juce::WebInputStream& stream, const std::function<void()>& connected)
    {
        {
            std::lock_guard<std::mutex> guard(lock);
            if (stopping) return;
            active = &stream;
        }
        if (stream.connect(nullptr)) connected();
        std::lock_guard<std::mutex> guard(lock);
        active = nullptr;
    }

    std::thread worker;
    std::mutex lock;
    juce::WebInputStream* active = nullptr;
    std::atomic<bool> stopping {false};
};
