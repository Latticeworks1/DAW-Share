#pragma once
#include <juce_core/juce_core.h>

namespace AuthNavigation
{
// The callback is intercepted before navigation. No DNS lookup or HTTP server is needed.
inline juce::String callbackFor(const juce::String& nonce)
{
    return "https://puter-daw-share.invalid/auth/" + nonce;
}

inline juce::String loginUrl(const juce::String& callback)
{
    return juce::URL("https://puter.com/")
        .withParameter("action", "authme")
        .withParameter("redirectURL", callback).toString(true);
}

inline bool isPuterPage(const juce::String& text)
{
    const juce::URL url(text);
    const auto host = url.getDomain().toLowerCase();
    return url.getScheme().toLowerCase() == "https" && (url.getPort() == 0 || url.getPort() == 443)
        && (host == "puter.com" || host.endsWith(".puter.com"))
        && !text.fromFirstOccurrenceOf("://", false, false)
                .upToFirstOccurrenceOf("/", false, false).containsChar('@');
}

inline bool isProviderPage(const juce::String& text)
{
    const juce::URL url(text);
    if (url.getScheme() != "https" || (url.getPort() != 0 && url.getPort() != 443)) return false;
    const auto host = url.getDomain().toLowerCase();
    return host == "accounts.google.com" || host == "appleid.apple.com"
        || host == "login.microsoftonline.com" || host == "login.live.com"
        || host == "github.com" || host == "discord.com";
}

struct Return
{
    bool matches = false;
    juce::String callback;
    juce::String token;
    juce::String error;
};

inline Return parseReturn(const juce::String& text, const juce::String& expected)
{
    if (expected.isEmpty() || text.upToFirstOccurrenceOf("?", false, false) != expected)
        return {};
    Return result;
    result.matches = true;
    result.callback = expected;
    const juce::URL url(text);
    const auto& names = url.getParameterNames();
    const auto& values = url.getParameterValues();
    int tokens = 0;
    for (int index = 0; index < names.size(); ++index)
    {
        if (names[index] == "token") { ++tokens; result.token = values[index]; }
        if (names[index] == "error") result.error = "Puter did not approve sign-in.";
    }
    if (result.error.isNotEmpty() || tokens != 1 || result.token.isEmpty()
        || result.token.length() > 16384 || result.token.trim() != result.token
        || result.token.containsAnyOf("\r\n\t") || text.containsChar('#'))
    {
        result.token.clear();
        result.error = "Puter returned an invalid or incomplete sign-in response. Please try again.";
    }
    return result;
}
}
