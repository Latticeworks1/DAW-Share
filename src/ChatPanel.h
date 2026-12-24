#pragma once
#include "Glass.h"
#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>

// The conversation at the trailing edge of the window: messages, previews of links, a field to write in, and the YouTube
// player above them while a video is open.
class ChatPanel final : public juce::Component, public glass::Surface
{
public:
    explicit ChatPanel(ShareProcessor&);
    ~ChatPanel() override;
    void update(const ShareProcessor::SessionState&);
    void resized() override;
    void paint(juce::Graphics&) override;
    void paintBehind(juce::Graphics&) override;
    void write() { if (entry.isShowing() && entry.isEnabled()) entry.grabKeyboardFocus(); }

    void play(const juce::String& url, const juce::String& title);
    void closeVideo();
    // The player is a system view that is drawn over everything else in the window. While a request covers the window the
    // player is paused and out of the way.
    void cover(bool covered);
    // Whether this computer has the web view that the player needs. Without it a video opens in the browser.
    static bool canPlay();
    juce::WebBrowserComponent* playing() const;
    bool silent = false; // for tests

    static constexpr int narrowest = 320, widest = 520;

private:
    class Player;
    class Bubble;
    // Return sends and Shift-Return starts a new line.
    class Entry final : public juce::TextEditor
    {
    public:
        bool keyPressed(const juce::KeyPress& key) override
        {
            if (key.getKeyCode() == juce::KeyPress::returnKey && key.getModifiers().isShiftDown()) { insertTextAtCaret("\n"); return true; }
            return TextEditor::keyPressed(key);
        }
    };
    void send();
    bool atEnd() const { return viewport.getViewArea().getBottom() >= list.getHeight() - 4; }
    void rebuild(bool toEnd);
    void show(const chat::Video&, const juce::String& url, const juce::String& title);
    void open(const juce::String& url);

    ShareProcessor& share;
    juce::Label heading, empty, videoTitle;
    juce::Viewport viewport;
    juce::Component list;
    std::vector<std::unique_ptr<Bubble>> bubbles;
    Entry entry;
    glass::Button sendButton {"Send"}, closeButton {"Close Video"}, browserButton {"Open in Browser"};
    std::unique_ptr<Player> player;
    juce::String videoLink;
    int shownVersion = -1, shownSaving = 0, newest = 0;
    juce::Rectangle<int> shownArea;
    bool isCovered = false;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChatPanel)
};
