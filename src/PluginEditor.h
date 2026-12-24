#pragma once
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
        bool forLive = false;
        void paint(juce::Graphics&) override;
        void resized() override;
        std::function<void(bool)> onAnswer;
    private:
        juce::Rectangle<int> card() const;
        juce::String title, name, detail, extension;
        juce::TextButton decline {"Decline"}, accept {"Accept"};
    };
    void timerCallback() override;
    void refresh();
    ShareProcessor& share;
    bool joining = false; // Join was pressed and no code has been entered yet
    juce::Label headline, detail, roomCode, transferText, receivedHeading, notice;
    juce::TextButton startButton {"Start a session"}, joinButton {"Join with a code"}, reconnectButton {"Reconnect"};
    juce::TextButton endButton; // Back, Cancel, Stop or Disconnect, according to what there is to leave
    juce::TextEditor roomEntry, ownCode;
    juce::TextButton connectButton {"Connect"}, copyButton {"Copy code"}, pasteButton;
    juce::TextButton sendButton {"Send file..."}, liveButton {"Go live"}, recordButton {"Record"}, listenButton {"Stop listening"};
    const bool shortCodes = Rendezvous::server().isNotEmpty();
    juce::SharedResourcePointer<Updates> updates;
    juce::TextButton updateButton;
    juce::String updateLink;
    bool updateOpened = false;
    juce::String extraCopy;          // where a second installed copy is, if there is one
    double progress = 0.0;
    juce::ProgressBar bar {progress};
    std::array<DragHandle, 6> drags; // newest received files first
    juce::Colour tone;               // of the state dot; transparent while there is no session
    juce::Rectangle<int> dot;
    juce::uint32 copiedUntil = 0;
    OfferPanel offer;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String lastError;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ShareEditor)
};
