#pragma once
#include "Pairing.h"
#include "Rendezvous.h"

#include <filesystem>

// The username that people who have not connected with this computer can reach it by. The code server issues the session
// after a Puter sign-in in the browser. Requests to a username travel like requests between people who know each other,
// and once two people have connected they do know each other, so there is no list of friends here.
class Account
{
public:
    struct State
    {
        bool offered = false;   // the code server has usernames
        bool signedIn = false, signingIn = false;
        juce::String username, error;
    };

    ~Account() { browser.stop(); }

    void use(const juce::File& where) // the same file again does nothing
    {
        std::lock_guard<std::mutex> guard(lock);
        if (file == where) return;
        file = where;
        read();
    }

    // Another instance of the plugin may have signed in or out.
    void refresh() { std::lock_guard<std::mutex> guard(lock); if (file != juce::File()) read(); }

    State snapshot() const
    {
        std::lock_guard<std::mutex> guard(lock);
        return {offered, session.isNotEmpty(), signing, username, problem};
    }

    juce::String token() const { std::lock_guard<std::mutex> guard(lock); return session; }

    // From the answer of the code server to a look at the inbox: 401 without a session means that signing in is possible.
    void noteServer(int status)
    {
        if (status == 401) expired();
        std::lock_guard<std::mutex> guard(lock);
        if (status == 200 || status == 401) offered = true;
        else if (status == 404 || status == 503) offered = false;
    }

    // Message thread only, as is cancelSignIn.
    void signIn()
    {
        browser.stop();
        { std::lock_guard<std::mutex> guard(lock); signing = true; problem.clear(); }
        browser.start([this] { listenForSession(); });
    }

    void cancelSignIn()
    {
        browser.stop();
        std::lock_guard<std::mutex> guard(lock);
        signing = false;
        problem.clear();
    }

    void signOut()
    {
        std::lock_guard<std::mutex> guard(lock);
        session.clear();
        username.clear();
        write();
    }

    // The server no longer accepts the session.
    void expired()
    {
        std::lock_guard<std::mutex> guard(lock);
        if (session.isEmpty()) return;
        session.clear();
        write();
        problem = "Your sign-in expired. Sign in again.";
    }

    std::function<void(const juce::String&)> openBrowser = [](const juce::String& url) { juce::URL(url).launchInDefaultBrowser(); };

private:
    static constexpr int signInLimitMs = 5 * 60 * 1000;

    void read()
    {
        const auto json = file.existsAsFile() ? juce::JSON::parse(file.loadFileAsString()) : juce::var();
        session = json["session"].toString();
        username = json["username"].toString();
    }

    void write()
    {
        auto* object = new juce::DynamicObject();
        object->setProperty("session", session);
        object->setProperty("username", username);
        file.getParentDirectory().createDirectory();
        if (!file.replaceWithText(juce::JSON::toString(juce::var(object)))) { problem = "Could not save your sign-in."; return; }
        std::error_code ignored; // the file holds the session
        std::filesystem::permissions(std::filesystem::u8path(file.getFullPathName().toStdString()),
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, ignored);
    }

    void fail(const juce::String& message)
    {
        std::lock_guard<std::mutex> guard(lock);
        problem = message;
        signing = false;
    }

    // Opens the sign-in page and waits on this computer for the browser to come back with the session.
    void listenForSession()
    {
        juce::StreamingSocket listener;
        if (!listener.createListener(0, "127.0.0.1")) return fail("Could not wait for the browser on this computer.");
        const auto nonce = juce::Uuid().toString();
        openBrowser(Rendezvous::server() + "/signin?port=" + juce::String(listener.getBoundPort()) + "&state=" + nonce);
        const auto giveUp = juce::Time::currentTimeMillis() + signInLimitMs;
        while (!browser.stopped())
        {
            if (juce::Time::currentTimeMillis() > giveUp) return fail("Sign-in timed out.");
            if (listener.waitUntilReady(true, 100) != 1) continue;
            std::unique_ptr<juce::StreamingSocket> connection(listener.waitForNextConnection());
            if (connection == nullptr || connection->waitUntilReady(true, 2000) != 1) continue;
            char buffer[4096] {};
            const int size = connection->read(buffer, (int) sizeof buffer - 1, false);
            if (size <= 0) continue;
            const auto line = juce::String::fromUTF8(buffer, size).upToFirstOccurrenceOf("\r\n", false, false);
            const juce::URL url("http://127.0.0.1" + line.fromFirstOccurrenceOf(" ", false, false).upToFirstOccurrenceOf(" ", false, false));
            const auto value = [&](const char* name)
            {
                const int index = url.getParameterNames().indexOf(name);
                return index < 0 ? juce::String() : url.getParameterValues()[index];
            };
            const bool good = line.startsWith("GET /?") && value("state") == nonce
                              && value("session").isNotEmpty() && value("username").isNotEmpty();
            const juce::String text = good ? "Signed in. Close this window and return to DAW Share." : "This is not the sign-in that DAW Share started.";
            const juce::String response = juce::String("HTTP/1.1 ") + (good ? "200 OK" : "400 Bad Request")
                + "\r\nContent-Type: text/plain\r\nConnection: close\r\nContent-Length: " + juce::String(text.getNumBytesAsUTF8()) + "\r\n\r\n" + text;
            connection->write(response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
            if (!good) continue;
            std::lock_guard<std::mutex> guard(lock);
            session = value("session");
            username = value("username");
            signing = false;
            write();
            return;
        }
    }

    mutable std::mutex lock;
    juce::File file;
    juce::String session, username, problem;
    bool signing = false, offered = false;
    Rendezvous browser;
};
