#pragma once
#include "AuthNavigation.h"
#include <juce_gui_extra/juce_gui_extra.h>

class PuterBrowser final : public juce::WebBrowserComponent
{
public:
    PuterBrowser() : WebBrowserComponent(options()) {}
    std::function<void(const juce::String&)> onNavigation;
    std::function<void(const AuthNavigation::Return&)> onReturn;
    std::function<void(const juce::String&)> onError;
    std::function<void()> onClose;
    std::function<void()> onProviderRequest;
    juce::String expectedCallback;

    bool pageAboutToLoad(const juce::String& url) override
    {
        const auto result = AuthNavigation::parseReturn(url, expectedCallback);
        if (result.matches)
        {
            expectedCallback.clear(); // One shot: never replay a previous return.
            if (onReturn) onReturn(result);
            return false;
        }
        if (url == "about:blank") return true;
        // Puter can embed a Cloudflare challenge during account sign-in.
        const juce::URL target(url);
        if (target.getScheme() == "https" && target.getDomain() == "challenges.cloudflare.com"
            && (target.getPort() == 0 || target.getPort() == 443)) return true;
        if (AuthNavigation::isPuterPage(url))
        {
            if (onNavigation) onNavigation(juce::URL(url).getDomain());
            return true;
        }
        if (AuthNavigation::isProviderPage(url) && expectedCallback.isNotEmpty() && onProviderRequest)
            onProviderRequest();
        else if (onError) onError("For Google or another provider, return to files and choose Sign in with Puter · Google & others.");
        return false;
    }
    void newWindowAttemptingToLoad(const juce::String& url) override
    {
        // Follow ordinary Puter links in this pane. OAuth popups that require an
        // opener relationship need a separate WKWebView popup adapter.
        if (!AuthNavigation::isPuterPage(url))
        {
            if (AuthNavigation::isProviderPage(url) && expectedCallback.isNotEmpty() && onProviderRequest)
                onProviderRequest();
            else if (onError) onError("For Google or another provider, return to files and choose Sign in with Puter · Google & others.");
            return;
        }
        auto safe = juce::Component::SafePointer<PuterBrowser>(this);
        juce::MessageManager::callAsync([safe, url]() { if (safe != nullptr) safe->goToURL(url); });
    }
    bool pageLoadHadNetworkError(const juce::String&) override
    {
        if (onError) onError("Puter could not load. Check your connection, then Reload or Return to files.");
        return false;
    }
    void windowCloseRequest() override { if (onClose) onClose(); }
private:
    static Options options()
    {
        return Options()
#if JUCE_WINDOWS
            .withBackend(Options::Backend::webview2)
#endif
            .withNativeIntegrationEnabled(false);
    }
};
