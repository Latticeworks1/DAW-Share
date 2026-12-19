#include "PluginProcessor.h"
#include "PluginEditor.h"

ShareProcessor::ShareProcessor() : AudioProcessor(BusesProperties()
    .withInput("Input", juce::AudioChannelSet::stereo(), true)
    .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {}

ShareProcessor::~ShareProcessor() { endSession(); }

bool ShareProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    auto channels = layout.getMainOutputChannelSet();
    return (channels == juce::AudioChannelSet::mono() || channels == juce::AudioChannelSet::stereo())
        && channels == layout.getMainInputChannelSet();
}

void ShareProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals guard;
    for (int channel = getTotalNumInputChannels(); channel < buffer.getNumChannels(); ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());
    midi.clear();
    // Audio passes through; network and disk work never run here.
}

void ShareProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    destination.reset(); // Connection codes and local paths stay out of DAW project state.
}

juce::AudioProcessorEditor* ShareProcessor::createEditor() { return new ShareEditor(*this); }

juce::File ShareProcessor::receiveFolder()
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("DAW Share");
}

std::unique_ptr<Transfer> ShareProcessor::makeTransfer()
{
    receiveFolder().createDirectory();
    Transfer::Events events;
    events.status = [this](const std::string& text) { std::lock_guard<std::mutex> guard(lock); state.status = text; };
    events.progress = [this](bool sending, uint64_t done, uint64_t total, const std::string& name)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.sending = sending; state.done = done; state.total = total; state.name = name;
    };
    events.received = [this](const std::string& path)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.receivedPath = path; state.status = "Received " + juce::File(path).getFileName().toStdString();
    };
    events.error = [this](const std::string& text) { std::lock_guard<std::mutex> guard(lock); state.error = text; };
    events.offered = [this](const std::string& name, uint64_t size)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.offerName = juce::String::fromUTF8(name.c_str()); state.offerSize = size;
        state.done = 0; state.total = 0; state.error = {};
    };
    return std::make_unique<Transfer>(events, receiveFolder().getFullPathName().toStdString());
}

void ShareProcessor::endSession()
{
    std::unique_ptr<Transfer> old;
    {
        std::lock_guard<std::mutex> guard(lock);
        old = std::move(transfer);
        state = {};
    }
    old.reset(); // Destroyed outside the lock: its callbacks take the lock.
}

void ShareProcessor::startHost()
{
    endSession();
    auto fresh = makeTransfer();
    auto* raw = fresh.get();
    { std::lock_guard<std::mutex> guard(lock); transfer = std::move(fresh); state.status = "Creating code"; }
    raw->createOffer([this](std::string code)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.code = code; state.status = "Waiting for their reply code";
    });
}

void ShareProcessor::startJoin(const juce::String& offerCode)
{
    endSession();
    auto fresh = makeTransfer();
    auto* raw = fresh.get();
    { std::lock_guard<std::mutex> guard(lock); transfer = std::move(fresh); state.status = "Creating reply code"; }
    raw->acceptOffer(offerCode.toStdString(), [this](std::string code)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.code = code; state.status = "Send this reply code back";
    });
}

void ShareProcessor::applyReply(const juce::String& answerCode)
{
    Transfer* active = nullptr;
    {
        std::lock_guard<std::mutex> guard(lock);
        active = transfer.get();
        if (active != nullptr) state.status = "Connecting";
    }
    if (active != nullptr) active->acceptAnswer(answerCode.toStdString());
}

void ShareProcessor::sendFile(const juce::File& file)
{
    Transfer* active = nullptr;
    { std::lock_guard<std::mutex> guard(lock); active = transfer.get(); }
    if (active != nullptr) active->sendFile(file.getFullPathName().toStdString());
}

void ShareProcessor::respondToOffer(bool accept)
{
    Transfer* active = nullptr;
    {
        std::lock_guard<std::mutex> guard(lock);
        active = transfer.get();
        state.offerName = {};
        state.status = accept ? "Receiving" : "Declined";
    }
    if (active != nullptr) active->respond(accept);
}

ShareProcessor::SessionState ShareProcessor::snapshot() const
{
    std::lock_guard<std::mutex> guard(lock);
    auto copy = state;
    copy.open = transfer && transfer->isOpen();
    return copy;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ShareProcessor(); }
