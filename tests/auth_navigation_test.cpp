#include "../src/AuthNavigation.h"
#include "../src/LoopbackAuth.h"
#include <iostream>

int main()
{
    int failures = 0;
    const auto check = [&failures](bool condition, const char* description)
    {
        if (!condition) { ++failures; std::cerr << description << '\n'; }
    };
    using namespace AuthNavigation;
    const auto callback = callbackFor("test-nonce");
    check(isPuterPage("https://puter.com/"), "Puter root should be allowed");
    check(isPuterPage("https://docs.puter.com/help"), "Puter subdomain should be allowed");
    check(isPuterPage("https://puter.com:443/"), "Default TLS port should be allowed");
    check(isProviderPage("https://accounts.google.com/o/oauth2/auth"), "Google should trigger the system-browser handoff");
    check(isProviderPage("https://appleid.apple.com/auth/authorize"), "Apple should trigger the system-browser handoff");
    check(!isProviderPage("https://accounts.google.com.evil.example/"), "Provider lookalike must not trigger a handoff");
    check(!isProviderPage("http://accounts.google.com/"), "Provider handoff requires HTTPS");
    for (const auto* url : {"http://puter.com/", "https://puter.com.evil.example/",
                          "https://evilputer.com/", "https://puter.com:444/",
                          "https://user@puter.com/", "file:///tmp/test", "javascript:alert(1)",
                          "https://accounts.google.com/"})
        check(!isPuterPage(url), "Unsafe or unsupported navigation should be blocked");
    auto result = parseReturn(callback + "?token=abc%2Bdef%3D", callback);
    check(result.matches && result.token == "abc+def=" && result.error.isEmpty(), "Valid encoded token should be accepted");
    check(!parseReturn(callback + "-wrong?token=test", callback).matches, "Wrong callback path should be ignored");
    check(!parseReturn(callback + "?token=test", callbackFor("other-nonce")).matches, "Stale callback should be ignored");
    check(!parseReturn(callback + "?token=test", {}).matches, "Unsolicited callback should be ignored");
    for (const auto& suffix : juce::StringArray {"", "?token=", "?token=a&token=b", "?error=denied",
                                               "?token=a%0Ab", "?token=%20a", "?token=a#fragment"})
    {
        result = parseReturn(callback + suffix, callback);
        check(result.matches && result.token.isEmpty() && result.error.isNotEmpty(), "Invalid callback must not yield a token");
    }
    const juce::URL request(loginUrl(callback));
    check(request.getParameterValues()[request.getParameterNames().indexOf("redirectURL")] == callback,
          "AuthMe must preserve the nonce callback");
    check(!request.getParameterNames().contains("token_type"), "Do not request an account-management session token");
    const juce::String loopback = "http://127.0.0.1:50000/puter-daw-share/auth/test-nonce";
    const auto http = [](const juce::String& path, const juce::String& host = "127.0.0.1:50000")
    {
        return "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\n\r\n";
    };
    auto validated = LoopbackAuth::validateRequest(http("/puter-daw-share/auth/test-nonce?token=test-token"), loopback);
    check(validated.completes && validated.result.token == "test-token", "Valid HTTP callback should complete sign-in");
    check(!LoopbackAuth::validateRequest(http("/puter-daw-share/auth/test-nonce?token=test-token", "evil.example"), loopback).completes,
          "Foreign Host header must not complete sign-in");
    check(!LoopbackAuth::validateRequest(http("/puter-daw-share/auth/wrong-nonce?token=test-token"), loopback).completes,
          "Wrong nonce must not complete sign-in");
    check(!LoopbackAuth::validateRequest(http("/puter-daw-share/auth/test-nonce?token=a&token=b"), loopback).completes,
          "Duplicate tokens must not complete sign-in");
    check(!LoopbackAuth::validateRequest("POST / HTTP/1.1\r\nHost: 127.0.0.1:50000\r\n\r\n", loopback).completes,
          "POST must not complete sign-in");
    check(!LoopbackAuth::validateRequest("GET / HTTP/1.1\r\nHost: 127.0.0.1:50000\r\nHost: 127.0.0.1:50000\r\n\r\n", loopback).completes,
          "Duplicate Host headers must be rejected");

    // Exercise real sockets, including irrelevant requests before the successful return.
    juce::WaitableEvent returned;
    AuthNavigation::Return delivered;
    LoopbackAuth server([&](const AuthNavigation::Return& value) { delivered = value; returned.signal(); }, 5000);
    check(server.start(), "Loopback listener should start");
    if (server.getCallbackUrl().isNotEmpty())
    {
        const juce::URL destination(server.getCallbackUrl());
        const auto port = destination.getPort();
        const auto send = [&](const juce::String& target)
        {
            juce::StreamingSocket client;
            if (!client.connect("127.0.0.1", port, 1000)) return juce::String();
            const auto message = http(target, "127.0.0.1:" + juce::String(port));
            client.write(message.toRawUTF8(), static_cast<int>(message.getNumBytesAsUTF8()));
            juce::MemoryOutputStream response;
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000;
            while (juce::Time::getMillisecondCounterHiRes() < deadline)
            {
                if (client.waitUntilReady(true, 100) != 1) continue;
                char bytes[2048];
                const auto count = client.read(bytes, sizeof(bytes), false);
                if (count <= 0) break;
                response.write(bytes, static_cast<size_t>(count));
            }
            return response.toUTF8();
        };
        check(send("/favicon.ico").startsWith("HTTP/1.1 404"), "Irrelevant request should not end sign-in");
        const auto response = send("/" + destination.getSubPath() + "?token=synthetic-token");
        check(response.startsWith("HTTP/1.1 200"), "Real callback should receive success page");
        check(!response.contains("synthetic-token") && response.contains("Cache-Control: no-store"),
              "Response must not echo the token or permit caching");
        check(returned.wait(1000) && delivered.token == "synthetic-token", "Return should deliver the token to the owner");
    }
    juce::WaitableEvent expired;
    LoopbackAuth shortAttempt([&](const AuthNavigation::Return& value)
    {
        if (value.error.isNotEmpty() && value.token.isEmpty()) expired.signal();
    }, 100);
    check(shortAttempt.start() && expired.wait(1500), "Timed out listener should report a retryable failure");
    return failures == 0 ? 0 : 1;
}
