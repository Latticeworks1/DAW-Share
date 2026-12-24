#pragma once
#include "ChatPanel.h"
#include "PluginProcessor.h"
#include "Updates.h"
#include <juce_gui_extra/juce_gui_extra.h>

class ShareEditor final : public juce::AudioProcessorEditor,
                          public juce::FileDragAndDropTarget,
                          private juce::Timer
{
public:
    explicit ShareEditor(ShareProcessor&);
    ~ShareEditor() override;
    void resized() override;
    void paint(juce::Graphics&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
    void filesDropped(const juce::StringArray&, int, int) override;
private:
    // Buttons, fields and the progress bar drawn like macOS controls in the dark appearance.
    class Look final : public juce::LookAndFeel_V4
    {
    public:
        Look();
        juce::Font getTextButtonFont(juce::TextButton&, int) override;
        void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
        void drawButtonText(juce::Graphics&, juce::TextButton&, bool over, bool down) override;
        void drawProgressBar(juce::Graphics&, juce::ProgressBar&, int width, int height, double progress, const juce::String&) override;
        void fillTextEditorBackground(juce::Graphics&, int width, int height, juce::TextEditor&) override;
        void drawTextEditorOutline(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    };
    // What the connection is doing, from the change of the processor's totals over the last second.
    class NetworkPanel final : public juce::Component
    {
    public:
        NetworkPanel() { setTitle("Network"); setInterceptsMouseClicks(false, false); }
        void update(const ShareProcessor::SessionState&);
        void paint(juce::Graphics&) override;
        static constexpr int height = 96;
    private:
        struct Cell { juce::String label, value; };
        std::array<Cell, 8> cells;
        ShareProcessor::SessionState::Network before;
        juce::uint32 measuredAt = 0;
    };
    class DragHandle final : public juce::TextButton
    {
    public:
        DragHandle() = default;
        juce::File staged;
        void mouseDown(const juce::MouseEvent& event) override { dragging = false; TextButton::mouseDown(event); }
        void mouseDrag(const juce::MouseEvent& event) override
        {
            if (!dragging && event.getDistanceFromDragStart() > 5 && staged.existsAsFile())
                dragging = juce::DragAndDropContainer::performExternalDragDropOfFiles(
                    {staged.getFullPathName()}, false, this);
        }
    private:
        bool dragging = false;
    };
    // Covers the editor while a file is waiting: preview of name, type and size with Decline and Accept.
    class OfferPanel final : public juce::Component
    {
    public:
        OfferPanel();
        void show(const juce::String& fileName, uint64_t size);
        void showLive();
        void showRing(const juce::String& from);
        enum class About { file, live, ring } about = About::file;
        void paint(juce::Graphics&) override;
        void resized() override;
        std::function<void(bool)> onAnswer;
    private:
        juce::Rectangle<int> card() const;
        juce::String title, name, detail, extension;
        juce::TextButton decline {"Decline"}, accept {"Accept"};
    };
    // Fills the window while the other person asks for a pause, to be read across a room.
    class PausePanel final : public juce::Component
    {
    public:
        PausePanel();
        void paint(juce::Graphics&) override;
        void resized() override;
        juce::TextButton agree {"OK"};
    };
    void timerCallback() override;
    void refresh();
    void limitSize();
    static constexpr int chatWidth = 340; // what opening it adds to the window
    Look look; // before the controls that use it
    ShareProcessor& share;
    bool joining = false; // Join was pressed and no code has been entered yet
    juce::Label headline, detail, roomCode, transferText, receivedHeading, notice, version;
    juce::TextButton startButton {"Start a Session"}, joinButton {"Join with a Code"}, reconnectButton {"Reconnect"};
    juce::TextButton endButton; // Back, Cancel, Stop or Disconnect, according to what there is to leave
    juce::TextEditor roomEntry, ownCode;
    juce::TextButton connectButton {"Connect"}, copyButton {"Copy Code"}, pasteButton;
    juce::TextButton sendButton {juce::String::fromUTF8("Send File\xe2\x80\xa6")}, liveButton {"Go Live"}, recordButton {"Record"}, listenButton {"Stop Listening"}, pauseButton;
    const bool shortCodes = Rendezvous::server().isNotEmpty();
    juce::SharedResourcePointer<Updates> updates;
    juce::TextButton updateButton;
    juce::String updateLink;
    bool updateOpened = false;
    juce::String newerInstalled;     // a version on disk that runs only after a restart
    juce::uint32 lookedAt = 0;
    juce::String extraCopy;          // where a second installed copy is, if there is one
    NetworkPanel network;
    juce::TextButton networkButton;
    int footerLine = 0;              // where the line above the footer is drawn
    double progress = 0.0;
    juce::ProgressBar bar {progress};
    std::array<DragHandle, 6> drags; // newest received files first
    juce::Colour tone;               // of the state dot; transparent while there is no session
    juce::Rectangle<int> dot;
    juce::uint32 copiedUntil = 0;
    ChatPanel chat {share};
    juce::TextButton chatButton;
    OfferPanel offer;
    PausePanel pause;
    std::array<juce::TextButton, 4> contacts; // the most recent people
    std::array<juce::Label, 4> contactStates;
    juce::Label nameLabel;
    juce::TextEditor nameEntry;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String lastError;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ShareEditor)
};
