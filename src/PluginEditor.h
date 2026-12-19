#pragma once
#include "PluginProcessor.h"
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
        DragHandle() : TextButton("DRAG TO TRACK") {}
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
    bool joining = false; // Join was pressed and no code has been pasted yet
    juce::TextButton hostButton {"Host: new code"}, joinButton {"Join: paste code"}, reconnectButton {"Reconnect"}, resetButton {"Disconnect"};
    juce::Label step, status, received;
    juce::TextEditor ownCode;
    juce::TextButton copyButton {"Copy code"}, pasteButton {"Paste reply code"};
    juce::TextButton sendButton {"Send file..."};
    juce::Label ipBadge, roomCode;
    juce::TextEditor roomEntry;
    juce::TextButton connectButton {"Connect"};
    const bool shortCodes = Rendezvous::server().isNotEmpty();
    double progress = 0.0;
    juce::ProgressBar bar {progress};
    std::array<DragHandle, 6> drags; // newest received files first
    juce::TextButton recordButton {"Record"}, listenButton {"Stop listening"}, liveButton {"Go live"};
    bool wasOpen = false;
    juce::StringArray shownClips;
    OfferPanel offer;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String lastError;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ShareEditor)
};
