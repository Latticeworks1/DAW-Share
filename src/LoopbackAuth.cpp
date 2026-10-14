#include "LoopbackAuth.h"

LoopbackAuth::LoopbackAuth(Completion callback, int timeoutMilliseconds)
    : Thread("Puter sign-in callback"), completion(std::move(callback)), timeoutMs(timeoutMilliseconds) {}

LoopbackAuth::~LoopbackAuth()
{
    signalThreadShouldExit();
    // Reads and readiness checks are bounded, including incomplete browser connections.
    stopThread(2500);
    listener.close();
}

bool LoopbackAuth::start()
{
    if (isThreadRunning() || callbackUrl.isNotEmpty() || !listener.createListener(0, "127.0.0.1"))
        return false;
    callbackUrl = "http://127.0.0.1:" + juce::String(listener.getBoundPort())
        + "/puter-daw-share/auth/" + juce::Uuid().toString();
    return startThread();
}

LoopbackAuth::Request LoopbackAuth::validateRequest(const juce::String& headers, const juce::String& callback)
{
    Request result;
    if (headers.length() > 32768 || !headers.endsWith("\r\n\r\n")) return result;
    const auto lines = juce::StringArray::fromLines(headers);
    const auto first = juce::StringArray::fromTokens(lines[0], " ", "");
    if (first.size() != 3 || first[0] != "GET" || !first[2].startsWith("HTTP/1."))
    { result.status = 405; return result; }
    const auto authority = callback.fromFirstOccurrenceOf("://", false, false)
        .upToFirstOccurrenceOf("/", false, false);
    int hosts = 0;
    for (int index = 1; index < lines.size(); ++index)
    {
        const auto name = lines[index].upToFirstOccurrenceOf(":", false, false).trim().toLowerCase();
        if (name == "host")
        {
            ++hosts;
            if (lines[index].fromFirstOccurrenceOf(":", false, false).trim() != authority) return result;
        }
        // No request body is accepted. The callback is a top-level browser GET.
        if (name == "transfer-encoding") return result;
        if (name == "content-length" && lines[index].fromFirstOccurrenceOf(":", false, false).trim() != "0") return result;
    }
    if (hosts != 1 || !first[1].startsWithChar('/') || first[1].startsWith("//")) return result;
    result.result = AuthNavigation::parseReturn("http://" + authority + first[1], callback);
    if (!result.result.matches) { result.status = 404; return result; }
    result.status = result.result.error.isEmpty() ? 200 : 400;
    // Wrong/missing tokens leave the listener available for the real callback.
    result.completes = result.status == 200;
    return result;
}

void LoopbackAuth::respond(juce::StreamingSocket& socket, int status)
{
    const juce::String body = status == 200
        ? "<!doctype html><meta charset=utf-8><title>Puter DAW Share connected</title>"
          "<script>history.replaceState(null,'','/complete')</script>"
          "<h1>Connected to Puter DAW Share</h1><p>Return to your plugin. You can close this tab.</p>"
        : "<!doctype html><meta charset=utf-8><title>Puter DAW Share</title>"
          "<p>This sign-in return is invalid or expired. Continue from the plugin.</p>";
    const auto response = "HTTP/1.1 " + juce::String(status) + (status == 200 ? " OK\r\n" : " Error\r\n")
        + "Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
          "Referrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n"
          "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; frame-ancestors 'none'\r\n"
          "Connection: close\r\nContent-Length: " + juce::String(body.getNumBytesAsUTF8()) + "\r\n\r\n" + body;
    const auto* data = response.toRawUTF8();
    const auto size = static_cast<int>(response.getNumBytesAsUTF8());
    int sent = 0;
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000.0;
    while (!threadShouldExit() && sent < size && juce::Time::getMillisecondCounterHiRes() < deadline)
    {
        if (socket.waitUntilReady(false, 100) != 1) continue;
        const auto count = socket.write(data + sent, size - sent);
        if (count <= 0) break;
        sent += count;
    }
}

void LoopbackAuth::run()
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
    while (!threadShouldExit() && juce::Time::getMillisecondCounterHiRes() < deadline)
    {
        if (listener.waitUntilReady(true, 100) != 1) continue;
        std::unique_ptr<juce::StreamingSocket> socket(listener.waitForNextConnection());
        if (!socket) continue;
        juce::MemoryOutputStream received;
        const auto readDeadline = juce::Time::getMillisecondCounterHiRes() + 1500.0;
        bool completeHeaders = false;
        while (!threadShouldExit() && received.getDataSize() < 32768
            && juce::Time::getMillisecondCounterHiRes() < juce::jmin(readDeadline, deadline))
        {
            if (socket->waitUntilReady(true, 100) != 1) continue;
            char buffer[2048];
            const auto count = socket->read(buffer, sizeof(buffer), false);
            if (count <= 0) break;
            received.write(buffer, static_cast<size_t>(count));
            if (received.toUTF8().contains("\r\n\r\n")) { completeHeaders = true; break; }
        }
        if (threadShouldExit()) break;
        const auto request = completeHeaders ? validateRequest(received.toUTF8(), callbackUrl) : Request();
        respond(*socket, request.status);
        socket->close();
        if (request.completes)
        {
            listener.close();
            if (!threadShouldExit()) completion(request.result);
            return;
        }
    }
    listener.close();
    if (!threadShouldExit())
    {
        AuthNavigation::Return result;
        result.callback = callbackUrl;
        result.error = "Browser sign-in timed out. Please try again.";
        completion(result);
    }
}
