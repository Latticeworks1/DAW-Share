#pragma once
#include "Live.h"
#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>

// Keeps incoming audio audible while the DAW is not calling the plugin, as when it releases its audio device in the
// background. The incoming buffers have one reader at a time: the DAW while it calls the plugin, otherwise the plugin's
// own output.
namespace playback
{
constexpr juce::uint32 stalledAfterMs = 250; // well above the longest block a DAW uses
constexpr juce::uint32 quietAfterMs = 2000;  // the own output is closed when nothing has arrived for this long

class Incoming
{
public:
    live::Timeline stream;   // the preview, replaced by the uncompressed frames as they arrive

    // DAW audio thread.
    void fromHost(juce::AudioBuffer<float>& buffer, double rate)
    {
        hostCalled();
        read(buffer, rate, Reader::host);
    }
    void hostCalled() { lastHost = juce::Time::getMillisecondCounter(); }

    // Own output thread. Adds nothing while the DAW is calling.
    void fromOwnOutput(juce::AudioBuffer<float>& buffer, double rate)
    {
        ++ownBlocks;
        if (stalled()) read(buffer, rate, Reader::own);
    }

    // Network thread.
    void arrived() { lastArrival = juce::Time::getMillisecondCounter(); }

    bool stalled() const { return juce::Time::getMillisecondCounter() - lastHost.load() > stalledAfterMs; }
    bool arriving() const { return juce::Time::getMillisecondCounter() - lastArrival.load() < quietAfterMs; }
    // Audio of theirs has just gone out through the DAW or the own output.
    bool playing() const { return juce::Time::getMillisecondCounter() - lastPlayed.load() < 1000; }
    juce::uint32 blocksAskedByOwnOutput() const { return ownBlocks; }

private:
    enum class Reader { none, host, own };

    void read(juce::AudioBuffer<float>& buffer, double rate, Reader who)
    {
        if (reading.test_and_set(std::memory_order_acquire)) return; // the other thread is inside a block
        if (reader != Reader::none && reader != who) stream.catchUp();
        reader = who;
        if (stream.mix(buffer, rate)) lastPlayed = juce::Time::getMillisecondCounter();
        reading.clear(std::memory_order_release);
    }

    std::atomic_flag reading = ATOMIC_FLAG_INIT;
    Reader reader = Reader::none; // guarded by reading
    std::atomic<juce::uint32> lastHost {0}, lastArrival {0}, lastPlayed {0}, ownBlocks {0};
};

struct Output
{
    virtual ~Output() = default;
};

// Plays through the computer's default output and moves along when another device becomes the default, is unplugged or
// changes its sample rate. Message thread only.
class DefaultOutput final : private juce::Timer
{
public:
    explicit DefaultOutput(juce::AudioIODeviceCallback& source) : callback(source) {}
    ~DefaultOutput() override
    {
        stopTimer();
        devices.removeAudioCallback(&callback);
        devices.closeAudioDevice();
    }

    // Returns what went wrong, or an empty string. It keeps looking for a device either way.
    juce::String open()
    {
        const auto error = start();
        devices.addAudioCallback(&callback);
        startTimer(1000);
        return error;
    }

    juce::AudioDeviceManager devices;

private:
    juce::String start()
    {
        auto error = devices.initialise(0, 2, nullptr, true);
        if (error.isEmpty() && devices.getCurrentAudioDevice() == nullptr) error = "there is no output device";
        return error;
    }

    void timerCallback() override
    {
        auto* device = devices.getCurrentAudioDevice();
        auto* type = devices.getCurrentDeviceTypeObject();
        if (device == nullptr || type == nullptr) { start(); return; }
        const auto wanted = type->getDeviceNames(false)[type->getDefaultDeviceIndex(false)];
        auto setup = devices.getAudioDeviceSetup();
        if (wanted.isEmpty() || wanted == setup.outputDeviceName) return;
        setup.outputDeviceName = wanted;
        setup.sampleRate = 0.0; // the device's own
        setup.bufferSize = 0;
        setup.useDefaultOutputChannels = true;
        devices.setAudioDeviceSetup(setup, false);
    }

    juce::AudioIODeviceCallback& callback;
};

// Opened only while the DAW is not calling.
class DeviceOutput final : public Output, private juce::AudioIODeviceCallback
{
public:
    explicit DeviceOutput(Incoming& source) : incoming(source) {}
    juce::String open() { return device.open(); }
    juce::AudioDeviceManager& devices() { return device.devices; }

private:
    void audioDeviceAboutToStart(juce::AudioIODevice* started) override { rate = started->getCurrentSampleRate(); }
    void audioDeviceStopped() override {}
    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* output, int channels, int samples,
                                          const juce::AudioIODeviceCallbackContext&) override
    {
        juce::AudioBuffer<float> buffer(output, channels, samples);
        buffer.clear();
        incoming.fromOwnOutput(buffer, rate);
    }

    Incoming& incoming;
    double rate = 0.0;
    DefaultOutput device {*this}; // destroyed first, which stops the callbacks
};
}
