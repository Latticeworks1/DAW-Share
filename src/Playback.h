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
    live::Player player;     // the preview of a take
    live::Timeline stream;   // live audio: the preview, replaced by the uncompressed frames as they arrive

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
    juce::uint32 blocksAskedByOwnOutput() const { return ownBlocks; }

private:
    enum class Reader { none, host, own };

    void read(juce::AudioBuffer<float>& buffer, double rate, Reader who)
    {
        if (reading.test_and_set(std::memory_order_acquire)) return; // the other thread is inside a block
        if (reader != Reader::none && reader != who) stream.catchUp();
        reader = who;
        player.mix(buffer, rate);
        stream.mix(buffer, rate);
        reading.clear(std::memory_order_release);
    }

    std::atomic_flag reading = ATOMIC_FLAG_INIT;
    Reader reader = Reader::none; // guarded by reading
    std::atomic<juce::uint32> lastHost {0}, lastArrival {0}, ownBlocks {0};
};

struct Output
{
    virtual ~Output() = default;
};

// The computer's default output, opened only for the time it is needed. Message thread only.
class DeviceOutput final : public Output, private juce::AudioIODeviceCallback
{
public:
    explicit DeviceOutput(Incoming& source) : incoming(source) {}
    ~DeviceOutput() override
    {
        devices.removeAudioCallback(this);
        devices.closeAudioDevice();
    }

    // Returns what went wrong, or an empty string.
    juce::String open()
    {
        auto error = devices.initialise(0, 2, nullptr, true);
        if (error.isEmpty() && devices.getCurrentAudioDevice() == nullptr) error = "there is no output device";
        if (error.isEmpty()) devices.addAudioCallback(this);
        return error;
    }

private:
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override { rate = device->getCurrentSampleRate(); }
    void audioDeviceStopped() override {}
    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* output, int channels, int samples,
                                          const juce::AudioIODeviceCallbackContext&) override
    {
        juce::AudioBuffer<float> buffer(output, channels, samples);
        buffer.clear();
        incoming.fromOwnOutput(buffer, rate);
    }

    Incoming& incoming;
    juce::AudioDeviceManager devices;
    double rate = 0.0;
};
}
