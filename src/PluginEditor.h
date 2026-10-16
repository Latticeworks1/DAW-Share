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
    enum class Mode { none, host, join };
    void timerCallback() override;
    void refresh();
    ShareProcessor& share;
    Mode mode = Mode::none;
    juce::TextButton hostButton {"Host: create a code"}, joinButton {"Join: paste their code"}, resetButton {"Reset"};
    juce::Label step, status, received;
    juce::TextEditor ownCode;
    juce::TextButton copyButton {"Copy code"}, pasteButton {"Paste reply code"};
    juce::TextButton sendButton {"Send file..."};
    double progress = 0.0;
    juce::ProgressBar bar {progress};
    DragHandle drag;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String lastError, lastReceived;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ShareEditor)
};
