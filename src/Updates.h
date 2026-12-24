#pragma once
#include "Rendezvous.h"

// Looks for a newer release on GitHub. The answer is shared by every open DAW Share window in the process and is asked
// for again after six hours. Nothing is downloaded or run here: the update button opens the installer in the browser.
class Updates
{
public:
    struct Release { juce::String version, installer; };

    static juce::String page() { return "https://github.com/Latticeworks1/DAW-Share/releases/latest"; }

    static juce::String installerName()
    {
       #if JUCE_WINDOWS
        return "DAW-Share-windows-setup.exe";
       #elif JUCE_MAC && JUCE_ARM
        return "DAW-Share-macOS-arm64.pkg";
       #elif JUCE_MAC
        return "DAW-Share-macOS-x86_64.pkg";
       #else
        return {};
       #endif
    }

    // Versions are compared number by number; anything that is not a version is older than everything.
    static bool isNewer(const juce::String& version, const juce::String& than)
    {
        const auto numbers = [](const juce::String& text)
        {
            std::array<int, 3> parts {-1, 0, 0};
            const auto fields = juce::StringArray::fromTokens(text, ".", "");
            if (text.isEmpty() || text.length() > 16 || !text.containsOnly("0123456789.") || fields.size() > 3) return parts;
            for (int i = 0; i < fields.size(); ++i) parts[(size_t) i] = fields[i].getIntValue();
            return parts;
        };
        return numbers(version) > numbers(than);
    }

    // Empty unless the release is newer and already has the installer for this computer.
    static Release parse(const juce::String& json, const juce::String& installed, const juce::String& installer)
    {
        const auto release = juce::JSON::parse(json);
        const auto version = release["tag_name"].toString().trimCharactersAtStart("v");
        if (!isNewer(version, installed) || installer.isEmpty()) return {};
        if (const auto* assets = release["assets"].getArray())
            for (const auto& asset : *assets)
            {
                const auto url = asset["browser_download_url"].toString();
                if (asset["name"].toString() == installer && url.startsWith("https://github.com/Latticeworks1/DAW-Share/releases/download/"))
                    return {version, url};
            }
        return {};
    }

    void check() // message thread
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (asked && now - askedAt < 6u * 60u * 60u * 1000u) return;
        asked = true;
        askedAt = now;
        web.start([this]
        {
            const auto reply = web.fetch(juce::URL("https://api.github.com/repos/Latticeworks1/DAW-Share/releases/latest"), false, 15000);
            if (reply.status != 200) return; // offline or refused: try again later, say nothing
            const auto found = parse(reply.body, DAW_SHARE_VERSION, installerName());
            std::lock_guard<std::mutex> inner(lock);
            latest = found;
        });
    }

    Release available() const { std::lock_guard<std::mutex> guard(lock); return latest; }

    // Copies in the standard plugin folders. With more than one, the DAW may load the old one.
    static juce::Array<juce::File> installedCopies()
    {
        juce::Array<juce::File> found;
       #if JUCE_WINDOWS
        const juce::File folders[] {
            juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory).getChildFile("Common Files/VST3"),
            juce::File::getSpecialLocation(juce::File::windowsLocalAppData).getChildFile("Programs/Common/VST3")};
       #elif JUCE_MAC
        const juce::File folders[] {juce::File("/Library/Audio/Plug-Ins/VST3"), juce::File("~/Library/Audio/Plug-Ins/VST3")};
       #else
        const juce::File folders[] {juce::File("~/.vst3")};
       #endif
        for (const auto& folder : folders)
            if (const auto copy = folder.getChildFile("DAW Share.vst3"); copy.exists()) found.add(copy);
        return found;
    }

private:
    mutable std::mutex lock;
    Release latest;
    bool asked = false;
    juce::uint32 askedAt = 0;
    Rendezvous web; // destroyed first, which stops the request that uses the fields above
};
