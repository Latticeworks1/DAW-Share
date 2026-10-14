#pragma once
#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include "PuterBrowser.h"
#include "LoopbackAuth.h"

class ShareBrowser final : public juce::WebBrowserComponent
{
public:
    explicit ShareBrowser(const Options& options) : WebBrowserComponent(options) {}
    bool pageAboutToLoad(const juce::String& url) override
    {
        return url.startsWith(getResourceProviderRoot()) || url == "about:blank";
    }
    void newWindowAttemptingToLoad(const juce::String&) override {}
};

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
        DragHandle() : TextButton("Stage a cloud file below, then drag from here into your DAW") {}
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
    juce::WebBrowserComponent::Options browserOptions();
    void importFiles(const juce::StringArray&);
    void beginAuth(juce::WebBrowserComponent::NativeFunctionCompletion);
    void beginBrowserAuth(juce::WebBrowserComponent::NativeFunctionCompletion);
    void switchAuthToBrowser();
    void finishAuth(const AuthNavigation::Return&);
    void returnToFiles(const juce::String& reason);
    void showPuter(const juce::String& url);
    void timerCallback() override;
    juce::ThreadPool workers {1};
    juce::File cache;
    juce::TextButton choose {"Choose files / drop files onto this bar to upload"};
    DragHandle drag;
    std::unique_ptr<juce::FileChooser> chooser;
    ShareBrowser browser;
    juce::TextButton openPuter {"Open Puter"};
    juce::TextButton back {"Back"}, forward {"Forward"}, reload {"Reload"}, closePuter {"Return to files / cancel sign-in"};
    juce::TextButton browserSignIn {"Google / browser"};
    juce::Label remoteStatus;
    std::unique_ptr<PuterBrowser> puterBrowser;
    std::unique_ptr<LoopbackAuth> loopbackAuth;
    juce::WebBrowserComponent::NativeFunctionCompletion authCompletion;
    juce::String activeAuthCallback;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ShareEditor)
};
