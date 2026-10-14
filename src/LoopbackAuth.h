#pragma once
#include "AuthNavigation.h"

// Each attempt owns one loopback-only, ephemeral listener and a random return path.
// The worker never touches the audio thread or editor. Owner callbacks marshal to the GUI.
class LoopbackAuth final : private juce::Thread
{
public:
    using Completion = std::function<void(const AuthNavigation::Return&)>;
    explicit LoopbackAuth(Completion callback, int timeoutMilliseconds = 180000);
    ~LoopbackAuth() override;
    bool start();
    juce::String getCallbackUrl() const { return callbackUrl; }
    juce::String getLoginUrl() const { return AuthNavigation::loginUrl(callbackUrl); }

    struct Request
    {
        int status = 400;
        bool completes = false;
        AuthNavigation::Return result;
    };
    static Request validateRequest(const juce::String& headers, const juce::String& callbackUrl);

private:
    void run() override;
    void respond(juce::StreamingSocket&, int status);
    juce::StreamingSocket listener;
    juce::String callbackUrl;
    Completion completion;
    int timeoutMs;
};
