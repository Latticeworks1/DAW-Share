#include "PluginEditor.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>

// The standalone companion transfers files and plays a friend's live stream. It opens no input device.
// VST3/AU keep their normal processor and host-managed audio routing.
class ShareApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "DAW Share"; }
    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const juce::String&) override { window = std::make_unique<Window>(); }
    void shutdown() override { window.reset(); }
    void systemRequestedQuit() override { quit(); }
private:
    class Window final : public juce::DocumentWindow
    {
    public:
        Window() : DocumentWindow("DAW Share", juce::Colour(0xff0d1117), allButtons)
        {
            processor.canStream = false;
            devices.initialise(0, 2, nullptr, true);
            output.setProcessor(&processor);
            devices.addAudioCallback(&output);
            setUsingNativeTitleBar(true);
            setContentOwned(processor.createEditor(), true);
            setResizable(true, false);
            setResizeLimits(640, 480, 1400, 1100);
            centreWithSize(getWidth(), getHeight());
            setVisible(true);
        }
        ~Window() override
        {
            clearContentComponent();
            devices.removeAudioCallback(&output);
            output.setProcessor(nullptr);
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    private:
        ShareProcessor processor;
        juce::AudioDeviceManager devices;
        juce::AudioProcessorPlayer output;
    };
    std::unique_ptr<Window> window;
};

JUCE_CREATE_APPLICATION_DEFINE(ShareApplication)
