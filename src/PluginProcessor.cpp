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
    events.status = [this](const std::string& text)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.status = text;
        if (juce::String(text).startsWith("Connected")) state.route = text;
    };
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
    rendezvous.stop(); // its job uses the transfer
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
    notePeer(offerCode);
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
    notePeer(answerCode);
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

juce::String ShareProcessor::waitForCode()
{
    for (int i = 0; i < 400 && !rendezvous.stopped(); ++i)
    {
        {
            std::lock_guard<std::mutex> guard(lock);
            if (state.code.isNotEmpty() || state.error.isNotEmpty()) return state.code;
        }
        juce::Thread::sleep(50);
    }
    return {};
}

void ShareProcessor::serverProblem(const juce::String& message)
{
    if (rendezvous.stopped()) return;
    std::lock_guard<std::mutex> guard(lock);
    state.serverFailed = true;
    state.status = message;
}

void ShareProcessor::hostRoom()
{
    startHost();
    rendezvous.start([this]
    {
        const auto offer = waitForCode();
        if (offer.isEmpty()) return;
        const auto created = rendezvous.request("/rooms", offer);
        const auto room = juce::JSON::parse(created.body)["room"].toString();
        if (created.status != 201 || room.isEmpty()) return serverProblem("The code server did not answer. Use the long code.");
        {
            std::lock_guard<std::mutex> guard(lock);
            state.room = room; state.status = "Waiting for them to enter the code";
        }
        for (int failures = 0; !rendezvous.stopped();)
        {
            const auto reply = rendezvous.request("/rooms/" + room + "/answer");
            if (reply.status == 200) return applyReply(juce::JSON::parse(reply.body)["code"].toString());
            if (reply.status == 204) { failures = 0; continue; }
            if (reply.status == 404) return serverProblem("The code expired. Press Host for a new one.");
            if (++failures >= 3) return serverProblem("Lost the code server. Press Host to try again.");
            juce::Thread::sleep(1000);
        }
    });
}

void ShareProcessor::joinRoom(const juce::String& typed)
{
    endSession();
    const auto room = typed.toUpperCase().retainCharacters("ABCDEFGHJKMNPQRSTUVWXYZ23456789");
    if (room.length() != 6) { std::lock_guard<std::mutex> guard(lock); state.error = "The code is six letters and numbers."; return; }
    { std::lock_guard<std::mutex> guard(lock); state.status = "Looking up the code"; }
    rendezvous.start([this, room]
    {
        const auto found = rendezvous.request("/rooms/" + room);
        if (rendezvous.stopped()) return;
        if (found.status != 200)
        {
            std::lock_guard<std::mutex> guard(lock);
            state.status = {};
            state.error = found.status == 404 ? "No such code. Check it, or ask for a new one."
                        : found.status == 409 ? "That code has already been used."
                        : "The code server did not answer.";
            return;
        }
        Transfer* active = nullptr;
        {
            auto fresh = makeTransfer();
            active = fresh.get();
            std::lock_guard<std::mutex> guard(lock);
            transfer = std::move(fresh); state.status = "Connecting";
        }
        const auto theirs = juce::JSON::parse(found.body)["code"].toString();
        notePeer(theirs);
        active->acceptOffer(theirs.toStdString(), [this](std::string code)
        {
            std::lock_guard<std::mutex> guard(lock);
            state.code = code;
        });
        const auto answer = waitForCode();
        if (answer.isNotEmpty() && rendezvous.request("/rooms/" + room + "/answer", answer).status != 204)
            serverProblem("Could not send the reply. Ask for a new code.");
    });
}

void ShareProcessor::notePeer(const juce::String& theirCode)
{
    std::string sdp;
    if (!Transfer::decodeCode(theirCode.toStdString(), sdp)) return;
    bool ipv6 = false;
    for (const auto& line : juce::StringArray::fromLines(juce::String(sdp)))
    {
        // a=candidate:<foundation> <component> <transport> <priority> <address> <port> typ <type>
        const auto fields = juce::StringArray::fromTokens(line.trim(), " ", "");
        if (line.startsWith("a=candidate:") && fields.size() > 4 && fields[4].containsChar(':')
            && !fields[4].startsWithIgnoreCase("fe80") && fields[4] != "::1") ipv6 = true;
    }
    std::lock_guard<std::mutex> guard(lock);
    state.peerKnown = true; state.peerHasIPv6 = ipv6;
}

ShareProcessor::SessionState ShareProcessor::snapshot() const
{
    std::lock_guard<std::mutex> guard(lock);
    auto copy = state;
    copy.open = transfer && transfer->isOpen();
    return copy;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ShareProcessor(); }
