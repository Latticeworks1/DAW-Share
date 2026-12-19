#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Rendezvous.h"
#include "Transfer.h"

// The processor owns the connection so a transfer continues while the host closes and reopens the editor.
class ShareProcessor final : public juce::AudioProcessor
{
public:
    struct SessionState
    {
        juce::String status, code, error, name, receivedPath;
        bool open = false, sending = false;
        uint64_t done = 0, total = 0;
        juce::String room;          // short code shown by the host
        bool serverFailed = false;  // fall back to the long pasted codes
        juce::String route;         // how the open connection travels, e.g. "Connected directly over IPv6"
        bool peerKnown = false, peerHasIPv6 = false; // read from the addresses in their connection description
        juce::String offerName; // non-empty while a file is waiting to be accepted
        uint64_t offerSize = 0;
    };

    ShareProcessor();
    ~ShareProcessor() override;
    const juce::String getName() const override { return "DAW Share"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override {}

    // Message thread only.
    void startHost();
    void startJoin(const juce::String& offerCode);
    void applyReply(const juce::String& answerCode);
    // Short-code versions, used when a code server is configured.
    void hostRoom();
    void joinRoom(const juce::String& room);
    void sendFile(const juce::File&);
    void respondToOffer(bool accept);
    void endSession();
    SessionState snapshot() const;
    static juce::File receiveFolder();

private:
    std::unique_ptr<Transfer> makeTransfer();
    mutable std::mutex lock;
    SessionState state;
    std::unique_ptr<Transfer> transfer;
    juce::String waitForCode();
    void notePeer(const juce::String& theirCode);
    void serverProblem(const juce::String& message);
    Rendezvous rendezvous; // declared after transfer so that it stops first
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ShareProcessor)
};
