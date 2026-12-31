#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Updates.h"

namespace
{
constexpr int silenceLimitMs = 12000;  // nothing from them for this long means the connection is gone
constexpr int pingEveryMs = 2000;
constexpr int hostAttemptMs = 25000;   // the two sides retry at different periods so that their attempts overlap
constexpr int guestAttemptMs = 15000;
constexpr int explainAfterMs = 60000;
constexpr int introductionMs = 5000;   // a version that has not introduced itself by now is older than 0.5.3
constexpr int noArrivalMs = 5000;      // live audio sent for this long with no receipt is not understood
constexpr int heardLastsMs = 3000;     // reports of playback come once a second
constexpr int pauseAnswerMs = 3000;    // a version that knows the request reports on it within a fraction of a second
const char* const unreachable = "Peer unreachable";

juce::int64 now() { return juce::Time::currentTimeMillis(); }

bool sameCode(const juce::String& a, const juce::String& b)
{
    std::string first, second;
    return Transfer::decodeCode(a.toStdString(), first) && Transfer::decodeCode(b.toStdString(), second) && first == second;
}
}

ShareProcessor::ShareProcessor() : AudioProcessor(BusesProperties()
    .withInput("Input", juce::AudioChannelSet::stereo(), true)
    .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    linkAudio.folder = receiveFolder();
    linkAudio.onSaved = [this](const juce::File& file)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.clips.insert(0, file.getFullPathName());
    };
    startTimer(100);
}

ShareProcessor::~ShareProcessor()
{
    stopTimer();
    output.reset();
    boxes.stop();
    previews.stop();
    endSession();
}

void ShareProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    incoming.hostCalled(); // bypassed is silent on purpose, not stopped
    AudioProcessor::processBlockBypassed(buffer, midi);
}

// The person asking needs to know whether the request can be seen at all, also when the window is closed or opened later.
void ShareProcessor::reportPauseSeen()
{
    const bool showing = windowShowing();
    std::shared_ptr<Transfer> current;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (!state.pauseAsked || pauseReported == (int) showing) return;
        pauseReported = (int) showing;
        current = transfer;
    }
    if (current) current->pause(showing ? Transfer::Pause::shown : Transfer::Pause::hidden);
}

void ShareProcessor::timerCallback()
{
    reportPauseSeen();
    lookForRequests();
    bool listening = false;
    {
        std::lock_guard<std::mutex> guard(lock);
        listening = canStream && state.listening && state.phase == Phase::connected;
    }
    if (!(listening && incoming.arriving() && incoming.stalled() && hostAway()))
    {
        output.reset();
        retryOutputAt = 0;
        return;
    }
    if (output != nullptr || juce::Time::getMillisecondCounter() < retryOutputAt) return;
    juce::String error;
    output = openOutput(error);
    if (output != nullptr) return;
    retryOutputAt = juce::Time::getMillisecondCounter() + 5000;
    std::lock_guard<std::mutex> guard(lock);
    state.error = "Could not play their audio while the DAW is stopped: " + error;
}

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
    // The input passes through; network and disk work never run here. Capture comes before the mix, so the other
    // side's audio is never recorded or sent back to them.
    if (isNonRealtime())
    {
        // An export: their audio must not end up in the file, and what is rendered faster than it plays is not live.
        // The DAW counts as stopped meanwhile, so their audio moves to the own output.
        return;
    }
    capture.push(buffer, hostRate);
    incoming.fromHost(buffer, hostRate);
}

void ShareProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    destination.reset(); // Connection codes and local paths stay out of DAW project state.
}

juce::AudioProcessorEditor* ShareProcessor::createEditor()
{
    auto* editor = new ShareEditor(*this);
    window = editor;
    return editor;
}

juce::File ShareProcessor::receiveFolder()
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("DAW Share");
}

std::shared_ptr<Transfer> ShareProcessor::link() const
{
    std::lock_guard<std::mutex> guard(lock);
    return transfer;
}

// Each callback checks that its connection is still the current one before it records anything.
std::shared_ptr<Transfer> ShareProcessor::makeTransfer(const Transfer::Identity& identity)
{
    receiveFolder().createDirectory();
    int mine = 0;
    {
        std::lock_guard<std::mutex> guard(lock);
        mine = ++generation;
        openedFlag = closedFlag = asked = false;
        state.theyAccept = state.liveOffered = state.pauseAsked = false;
        state.pauseRequest = SessionState::PauseRequest::none;
        state.peerVersion = {};
        peerFormat = 0;
        met = {};
        myNumber = People::randomHex();
        openedAt = heardAt = streamingSince = 0;
        inFlight = {};
        state.theyChat = false;
    }
    const auto record = [this, mine](std::function<void()> change)
    {
        std::lock_guard<std::mutex> guard(lock);
        if (mine == generation) change();
    };
    Transfer::Events events;
    events.status = [this, record](const std::string& text)
    {
        record([&]
        {
            if (juce::String(text).startsWith("Connected")) state.route = text;
            else state.status = text;
        });
    };
    events.progress = [this, record](bool sending, uint64_t done, uint64_t total, const std::string& name)
    {
        record([&] { state.sending = sending; state.done = done; state.total = total; state.name = juce::String::fromUTF8(name.c_str()); });
    };
    events.received = [this, record](const std::string& path)
    {
        record([&]
        {
            const auto file = juce::File(juce::String::fromUTF8(path.c_str()));
            state.clips.insert(0, file.getFullPathName());
            state.receivedPath = file.getFullPathName();
            state.status = "Received " + file.getFileName();
        });
    };
    events.error = [this, record](const std::string& text)
    {
        record([&]
        {
            // While retrying, an unreachable peer is the expected state and not an error to report.
            if (state.phase == Phase::connecting && juce::String(text).startsWith(unreachable)) return;
            state.error = text;
        });
    };
    events.offered = [this, record](const std::string& name, uint64_t size)
    {
        record([&]
        {
            state.offerName = juce::String::fromUTF8(name.c_str()); state.offerSize = size;
            state.done = 0; state.total = 0; state.error = {};
        });
    };
    events.liveOffered = [this, record] { record([&] { state.liveOffered = true; }); };
    events.liveAnswered = [this, record](bool accepted)
    {
        record([&]
        {
            state.theyAccept = accepted;
            declined = !accepted;
            state.status = accepted ? "They accepted" : "They are not listening. Recordings stay in My takes.";
        });
    };
    events.delivered = [this, record](const std::string& name, bool verified)
    {
        record([&]
        {
            const auto file = juce::String::fromUTF8(name.c_str());
            if (file != inFlight) return;
            inFlight = {};
            for (int i = takes.size(); --i >= 0;)
                if (takes[i].getFileName() == file) takes.remove(i);
            state.status = verified ? "They have " + file : "They did not take " + file + ". It stays in My takes.";
        });
    };
    events.audio = [this](const std::byte* data, size_t size) { incoming.arrived(); preview.push(data, size); };
    events.pcm = [this](const std::byte* data, size_t size) { incoming.arrived(); incoming.stream.push(data, size); };
    events.introduced = [this, record](int format, const std::string& version)
    {
        record([&] { peerFormat = format; state.peerVersion = juce::String(version).retainCharacters("0123456789."); });
    };
    events.identified = [this, record](const std::string& id, const std::string& number, const std::string& name)
    {
        People::Person person {id, People::cleanName(juce::String::fromUTF8(name.c_str())), number, now()};
        if (People::isHex(person.id) && People::isHex(person.secret))
            record([&]
            {
                met = person;
                // The conversation belongs to one person, and the next one must not read it.
                if (talkingWith.isNotEmpty() && talkingWith != person.id)
                {
                    talk.clear();
                    state.chatUnread = 0;
                    state.chatLatest = {};
                    ++state.chatVersion;
                }
                talkingWith = person.id;
            });
    };
    events.chat = [this, mine](const std::string& json) { return heard(mine, juce::String::fromUTF8(json.data(), (int) json.size())); };
    events.played = [this, record] { record([&] { heardAt = now(); }); };
    events.pause = [this, record](Transfer::Pause what)
    {
        record([&]
        {
            using Request = SessionState::PauseRequest;
            const bool waiting = state.pauseRequest != Request::none;
            switch (what)
            {
                case Transfer::Pause::ask: state.pauseAsked = true; pauseReported = -1; break;
                case Transfer::Pause::cancel: state.pauseAsked = false; break;
                case Transfer::Pause::shown: if (waiting) state.pauseRequest = Request::shown; break;
                case Transfer::Pause::hidden: if (waiting) state.pauseRequest = Request::hidden; break;
                case Transfer::Pause::agreed:
                    if (!waiting) break;
                    state.pauseRequest = Request::none;
                    state.status = "They saw your request and pressed OK.";
                    break;
            }
        });
    };
    events.opened = [this, record] { record([&] { openedFlag = true; }); };
    events.closed = [this, record] { record([&] { closedFlag = true; }); };
    events.left = [this, record] { record([&] { state.theyLeft = true; closedFlag = true; }); };
    return std::make_shared<Transfer>(events, receiveFolder().getFullPathName().toStdString(), identity);
}

void ShareProcessor::stopThreads()
{
    capture.active = false;
    quit = true;
    if (supervisor.joinable()) supervisor.join();
    if (recorder.joinable()) recorder.join();
    quit = false;
    streaming = false;
}

void ShareProcessor::endSession()
{
    rendezvous.stop();
    stopThreads(); // the recorder thread closes a take in progress, so it is kept on disk
    std::shared_ptr<Transfer> old;
    {
        std::lock_guard<std::mutex> guard(lock);
        old = std::move(transfer);
        ++generation;
        if (askedPath.isNotEmpty()) outbox.emplace_back(askedPath + "/cancel", "CANCEL");
        askedPath = metByName = {};
        failUndelivered();
        cards.clear();
        const auto before = state;
        state = {};
        state.clips = before.clips;
        state.chatVersion = before.chatVersion;
        state.chatUnread = before.chatUnread;
        state.chatLatest = before.chatLatest;
        pairing = {};
        takes.clear();
        inFlight = {};
        openedFlag = closedFlag = asked = declined = false;
    }
    if (old) old->leave();
    old.reset(); // destroyed outside the lock: its callbacks take the lock
    preview.reset();
    incoming.stream.flush();
}

std::vector<chat::Message> ShareProcessor::messages() const
{
    std::lock_guard<std::mutex> guard(lock);
    return talk;
}

void ShareProcessor::readChat()
{
    std::lock_guard<std::mutex> guard(lock);
    state.chatUnread = 0;
}

void ShareProcessor::failUndelivered()
{
    for (auto& message : talk)
        if (message.mine && message.fate == chat::Message::Fate::sending) { message.fate = chat::Message::Fate::failed; ++state.chatVersion; }
}

namespace
{
std::string chatItem(std::initializer_list<std::pair<const char*, juce::var>> fields)
{
    auto* object = new juce::DynamicObject();
    const juce::var item(object);
    for (const auto& field : fields) object->setProperty(field.first, field.second);
    return juce::JSON::toString(item, true).toStdString();
}

std::string cardItem(int number, const chat::Card& card)
{
    return chatItem({{"card", number}, {"title", card.title}, {"image", chat::pack(card.image)}});
}
}

bool ShareProcessor::say(const juce::String& text)
{
    chat::Message message;
    message.text = chat::clean(text, chat::longest);
    message.mine = true;
    if (message.text.isEmpty()) return false;
    const auto links = chat::links(message.text);
    {
        std::lock_guard<std::mutex> guard(lock);
        if (transfer == nullptr || state.phase != Phase::connected || ! state.theyChat) return false;
        message.number = ++nextMessage;
        talk.push_back(message);
        if (talk.size() > chat::mostKept) talk.erase(talk.begin());
        ++state.chatVersion;
        if (! links.empty()) linksWanted.emplace_back(message.number, links.front().url);
    }
    deliver(message);
    if (! links.empty()) lookUpLinks();
    return true;
}

void ShareProcessor::sayAgain(int number)
{
    chat::Message message;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (transfer == nullptr || state.phase != Phase::connected || ! state.theyChat) return;
        for (auto& m : talk)
            if (m.mine && m.number == number && m.fate == chat::Message::Fate::failed) { m.fate = chat::Message::Fate::sending; message = m; }
        ++state.chatVersion;
    }
    if (message.number != 0) deliver(message);
}

void ShareProcessor::deliver(const chat::Message& message)
{
    const auto current = link();
    const bool sent = current && current->chat(chatItem({{"say", message.number}, {"text", message.text}}));
    if (sent && (message.card.title.isNotEmpty() || message.card.image.isValid())) current->chat(cardItem(message.number, message.card));
    if (sent) return;
    std::lock_guard<std::mutex> guard(lock);
    for (auto& m : talk) if (m.mine && m.number == message.number) { m.fate = chat::Message::Fate::failed; ++state.chatVersion; }
}

// An item of theirs, on a connection thread, which must not hold on to the connection. Returns the answer to it.
std::string ShareProcessor::heard(int connection, const juce::String& json)
{
    if (! chat::isFlat(json)) return {};
    const auto item = juce::JSON::parse(json);
    if (! item.isObject()) return {};
    const auto number = [&](const char* name) { return (int) item.getProperty(name, 0); };
    if (item.hasProperty("say"))
    {
        chat::Message message;
        message.number = number("say");
        message.text = chat::clean(item["text"].toString(), chat::longest);
        if (message.text.isEmpty()) return {};
        {
            std::lock_guard<std::mutex> guard(lock);
            if (connection != generation) return {};
            // Sent again because my confirmation did not reach them.
            const bool known = std::any_of(talk.begin(), talk.end(), [&](const auto& m) { return ! m.mine && m.number == message.number; });
            if (! known)
            {
                talk.push_back(message);
                if (talk.size() > chat::mostKept) talk.erase(talk.begin());
                ++state.chatVersion;
                ++state.chatUnread;
                state.chatLatest = chat::clean(message.text, 200, true);
            }
        }
        return chatItem({{"got", message.number}});
    }
    chat::Card card;
    if (item.hasProperty("card")) card = {chat::clean(item["title"].toString(), chat::longestTitle, true), chat::unpack(item["image"].toString())};
    std::lock_guard<std::mutex> guard(lock);
    if (connection != generation) return {};
    if (item.hasProperty("hello")) { state.theyChat = true; ++state.chatVersion; }
    else if (item.hasProperty("got"))
    {
        for (auto& m : talk) if (m.mine && m.number == number("got")) { m.fate = chat::Message::Fate::delivered; ++state.chatVersion; }
    }
    else if (item.hasProperty("card"))
    {
        for (auto& m : talk) if (! m.mine && m.number == number("card")) { m.card = card; ++state.chatVersion; }
    }
    return {};
}

// One link after another, so that a second message does not cut off the preview of the first.
void ShareProcessor::lookUpLinks()
{
    {
        std::lock_guard<std::mutex> guard(lock);
        if (lookingUpLinks) return;
        lookingUpLinks = true;
    }
    previews.start([this]
    {
        for (;;)
        {
            std::pair<int, juce::String> next;
            {
                std::lock_guard<std::mutex> guard(lock);
                if (linksWanted.empty() || previews.stopped()) { lookingUpLinks = false; return; }
                next = linksWanted.front();
                linksWanted.erase(linksWanted.begin());
            }
            const auto card = lookUpLink(next.second);
            if (card.title.isEmpty() && ! card.image.isValid()) continue;
            const auto item = cardItem(next.first, card);
            std::lock_guard<std::mutex> guard(lock);
            for (auto& m : talk) if (m.mine && m.number == next.first) { m.card = card; ++state.chatVersion; }
            if (state.phase == Phase::connected) cards.push_back(item);
        }
    });
}

void ShareProcessor::dismissMessage()
{
    std::lock_guard<std::mutex> guard(lock);
    state.error = state.status = {};
}

void ShareProcessor::startHost()
{
    endSession();
    const auto identity = Pairing::newIdentity();
    if (identity.port == 0)
    {
        std::lock_guard<std::mutex> guard(lock);
        state.error = "Could not create a connection identity.";
        return;
    }
    auto fresh = makeTransfer(identity);
    {
        std::lock_guard<std::mutex> guard(lock);
        transfer = fresh;
        pairing.hosting = true;
        pairing.me = identity;
        state.hosting = true;
        state.phase = Phase::awaitingReply;
    }
    const int mine = generation;
    fresh->createOffer([this, mine](std::string code)
    {
        std::lock_guard<std::mutex> guard(lock);
        if (mine != generation) return;
        state.code = pairing.myCode = code;
    });
    startSupervisor();
}

void ShareProcessor::startJoin(const juce::String& offerCode)
{
    std::string sdp;
    if (!Transfer::decodeCode(offerCode.toStdString(), sdp))
    {
        endSession();
        std::lock_guard<std::mutex> guard(lock);
        state.error = "That is not a valid code.";
        return;
    }
    const auto saved = Pairing::load(pairingFile);
    if (saved.usable() && !saved.hosting && sameCode(saved.theirCode, offerCode)) { reconnect(); return; }

    endSession();
    join(offerCode);
}

void ShareProcessor::join(const juce::String& offerCode)
{
    const auto identity = Pairing::newIdentity();
    notePeer(offerCode);
    {
        std::lock_guard<std::mutex> guard(lock);
        pairing.me = identity;
        pairing.theirCode = offerCode.trim();
        state.phase = Phase::connecting;
    }
    attempt();
    startSupervisor();
}

void ShareProcessor::applyReply(const juce::String& answerCode)
{
    std::string sdp;
    const bool valid = Transfer::decodeCode(answerCode.toStdString(), sdp);
    std::shared_ptr<Transfer> current;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (!state.hosting || state.phase == Phase::idle || state.phase == Phase::connected) return;
        if (!valid) { state.error = "That is not a valid code."; return; }
        const bool first = state.phase == Phase::awaitingReply;
        pairing.theirCode = answerCode.trim();
        state.phase = Phase::connecting;
        state.slow = false;
        state.error = state.status = {};
        tryingSince = now();
        nextAttempt = first ? now() + hostAttemptMs : now(); // a second paste starts over with the new code
        if (first) current = transfer;
    }
    notePeer(answerCode);
    if (current) current->acceptAnswer(answerCode.toStdString());
}

void ShareProcessor::reconnect()
{
    const auto saved = Pairing::load(pairingFile);
    endSession();
    if (!saved.usable())
    {
        std::lock_guard<std::mutex> guard(lock);
        state.error = "There is no saved connection. Exchange new codes.";
        return;
    }
    notePeer(saved.theirCode);
    {
        std::lock_guard<std::mutex> guard(lock);
        pairing = saved;
        state.hosting = saved.hosting;
        state.reconnecting = true;
        state.code = saved.myCode;
        state.phase = Phase::connecting;
        tryingSince = now();
        nextAttempt = now();
    }
    startSupervisor();
}

// Makes a new connection from what is already known about the other side.
void ShareProcessor::attempt()
{
    std::shared_ptr<Transfer> old;
    Pairing with;
    {
        std::lock_guard<std::mutex> guard(lock);
        old = std::move(transfer);
        ++generation;
        with = pairing;
        nextAttempt = now() + (with.hosting ? hostAttemptMs : guestAttemptMs);
        if (tryingSince == 0) tryingSince = now();
    }
    old.reset(); // releases the UDP port for the new connection
    auto fresh = makeTransfer(with.me);
    int mine = 0;
    {
        std::lock_guard<std::mutex> guard(lock);
        transfer = fresh;
        mine = generation;
    }
    if (with.hosting)
    {
        fresh->createOffer(nullptr);
        fresh->acceptAnswer(with.theirCode.toStdString());
    }
    else
    {
        fresh->acceptOffer(with.theirCode.toStdString(), [this, mine](std::string code)
        {
            std::lock_guard<std::mutex> guard(lock);
            if (mine != generation || pairing.myCode.isNotEmpty()) return; // the first reply code stays valid
            state.code = pairing.myCode = code;
            nextAttempt = now() + guestAttemptMs;
        });
    }
}

void ShareProcessor::connected()
{
    Pairing save;
    std::shared_ptr<Transfer> current;
    bool listening = false;
    juce::String number;
    {
        std::lock_guard<std::mutex> guard(lock);
        number = myNumber;
        openedFlag = false;
        state.asking = {};
        state.phase = Phase::connected;
        state.reconnecting = true;
        state.theyLeft = state.slow = false;
        state.error = {};
        tryingSince = 0;
        openedAt = now();
        save = pairing;
        current = transfer;
        listening = state.listening;
    }
    save.save(pairingFile);
    if (current) current->introduce(DAW_SHARE_VERSION);
    useSavedPeople();
    if (current) current->identify(people.myId().toStdString(), number.toStdString(), people.myName().toStdString());
    if (current) current->chat("{\"hello\":1}"); // after identify, so that they know whose conversation it is
    if (listening && current) current->respondLive(true); // consent carries over to the same paired machine
}

void ShareProcessor::lost()
{
    std::shared_ptr<Transfer> old;
    {
        std::lock_guard<std::mutex> guard(lock);
        old = std::move(transfer);
        ++generation;
        closedFlag = openedFlag = asked = false;
        state.phase = Phase::connecting;
        state.status = {};
        state.slow = false;
        failUndelivered();
        cards.clear();
        state.theyChat = false;
        state.theyAccept = state.liveOffered = state.sending = state.pauseAsked = false;
        state.pauseRequest = SessionState::PauseRequest::none;
        state.offerName = state.route = {};
        state.done = state.total = 0;
        inFlight = {};
        tryingSince = now();
        nextAttempt = now() + 500;
    }
    old.reset();
    preview.reset();
    incoming.stream.flush();
}

void ShareProcessor::startSupervisor()
{
    if (!supervisor.joinable()) supervisor = std::thread([this] { supervise(); });
}

void ShareProcessor::supervise()
{
    juce::int64 lastReport = 0;
    while (!quit)
    {
        juce::Thread::sleep(50);
        std::shared_ptr<Transfer> current;
        Phase phase;
        bool opened, closed, offered, listening;
        {
            std::lock_guard<std::mutex> guard(lock);
            current = transfer;
            phase = state.phase;
            opened = openedFlag;
            closed = closedFlag;
            offered = state.liveOffered;
            listening = state.listening;
        }
        if (opened && phase != Phase::connected) { connected(); continue; }
        if (phase == Phase::connected)
        {
            if (closed || (current && current->silentMs() > silenceLimitMs)) { current.reset(); lost(); continue; }
            if (offered && listening && current)
            {
                { std::lock_guard<std::mutex> guard(lock); state.liveOffered = false; }
                current->respondLive(true);
            }
            People::Person person;
            {
                std::lock_guard<std::mutex> guard(lock);
                std::swap(person, met);
                if (person.id.isNotEmpty()) person.secret = People::secretFrom(myNumber, person.secret);
                if (person.name.isEmpty()) person.name = metByName;
            }
            if (person.id.isNotEmpty()) people.add(person);
            std::vector<std::string> toSend;
            {
                std::lock_guard<std::mutex> guard(lock);
                toSend.swap(cards);
            }
            if (current) for (const auto& card : toSend) current->chat(card);
            if (current && incoming.playing() && now() - lastReport >= 1000) { lastReport = now(); current->reportPlayed(); }
            if (current && now() - lastPing >= pingEveryMs) { lastPing = now(); current->ping(); }
        }
        else if (phase == Phase::connecting)
        {
            bool due = false;
            {
                std::lock_guard<std::mutex> guard(lock);
                if (closed) { closedFlag = false; nextAttempt = juce::jmin(nextAttempt, now() + 2000); }
                // The first reply code must exist before the connection that produces it may be replaced.
                due = now() >= nextAttempt && (pairing.hosting || pairing.myCode.isNotEmpty() || !transfer);
                state.slow = tryingSince != 0 && now() - tryingSince > explainAfterMs;
            }
            if (due) { current.reset(); attempt(); }
        }
    }
}

void ShareProcessor::sendFile(const juce::File& file)
{
    if (auto current = link()) current->sendFile(file.getFullPathName().toStdString());
}

void ShareProcessor::respondToOffer(bool accept)
{
    std::shared_ptr<Transfer> current;
    {
        std::lock_guard<std::mutex> guard(lock);
        current = transfer;
        state.status = accept ? juce::String() : "You declined " + state.offerName;
        state.offerName = {};
    }
    if (current) current->respond(accept);
}

void ShareProcessor::respondToLive(bool accept)
{
    std::shared_ptr<Transfer> current;
    {
        std::lock_guard<std::mutex> guard(lock);
        current = transfer;
        state.liveOffered = false; state.listening = accept;
        state.status = {};
    }
    if (!accept) { preview.reset(); incoming.stream.flush(); }
    if (current) current->respondLive(accept);
}

void ShareProcessor::askToPause()
{
    std::shared_ptr<Transfer> current;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (state.phase != Phase::connected) return;
        state.pauseRequest = SessionState::PauseRequest::sent;
        pauseSentAt = now();
        current = transfer;
    }
    if (current) current->pause(Transfer::Pause::ask);
}

void ShareProcessor::cancelPauseRequest()
{
    std::shared_ptr<Transfer> current;
    {
        std::lock_guard<std::mutex> guard(lock);
        state.pauseRequest = SessionState::PauseRequest::none;
        current = transfer;
    }
    if (current) current->pause(Transfer::Pause::cancel);
}

void ShareProcessor::agreeToPause()
{
    std::shared_ptr<Transfer> current;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (!state.pauseAsked) return;
        state.pauseAsked = false;
        current = transfer;
    }
    if (current) current->pause(Transfer::Pause::agreed);
}

void ShareProcessor::startRecording() { beginCapture(false); }
void ShareProcessor::startLive() { beginCapture(true); }

void ShareProcessor::beginCapture(bool live)
{
    {
        std::lock_guard<std::mutex> guard(lock);
        if (!canStream || state.phase == Phase::idle || state.phase == Phase::awaitingReply || state.recording || state.live) return;
        if (hostRate <= 0.0) { state.error = "Start audio in your DAW first."; return; }
        (live ? state.live : state.recording) = true;
        streaming = live;
        newCapture = true;
        heardAt = streamingSince = 0;
        state.liveDropping = false;
        state.takeSeconds = 0.0;
        state.error = {};
        declined = asked = false;
    }
    if (!recorder.joinable()) recorder = std::thread([this] { recordLoop(); });
    capture.active = true;
}

void ShareProcessor::stopRecording() { capture.active = false; }
void ShareProcessor::stopLive() { capture.active = false; }

// Writes what the audio thread captured to the take, sends the preview, and delivers finished takes in order.
void ShareProcessor::recordLoop()
{
    live::TakeRecorder take(receiveFolder().getChildFile("My takes"));
    live::PreviewEncoder encoder;
    live::QualityChoice quality;
    // Frames captured so far, at the sender's rate. It only advances, so a later stream never reuses a position.
    uint64_t position = 1u << 20;
    std::vector<float> frames((size_t) live::blockFrames * 2);
    std::vector<std::byte> packet;
    double rate = 0.0;
    juce::int64 droppedAt = 0;
    const auto finish = [&]
    {
        const auto file = take.close();
        encoder.reset();
        std::lock_guard<std::mutex> guard(lock);
        state.recording = capture.active;
        if (file == juce::File()) { state.status = "Nothing was recorded. Is your DAW playing audio through the plugin?"; return; }
        takes.add(file);
        state.status = "Saved " + file.getFileName();
    };
    while (!quit)
    {
        const bool on = capture.active;
        std::shared_ptr<Transfer> current;
        bool listening = false;
        {
            std::lock_guard<std::mutex> guard(lock);
            current = transfer;
            listening = state.phase == Phase::connected && state.theyAccept;
        }
        while (capture.ready() >= (on ? live::blockFrames : 1) && !quit)
        {
            const double before = rate;
            const int count = capture.pop(frames.data(), live::blockFrames, rate);
            // The gap tells the listener that this is another stream, whose timing has to be measured afresh.
            const bool another = newCapture.exchange(false);
            if (another) quality.reset();
            if (another || std::abs(rate - before) > 0.5) position += (uint64_t) (rate * 6.0);
            const auto at = position;
            position += (uint64_t) count;
            if (listening && current)
            {
                std::lock_guard<std::mutex> guard(lock);
                if (streamingSince == 0) streamingSince = now();
            }
            if (streaming)
            {
                if (!listening || !current) continue;
                const auto wireRate = (uint32_t) std::llround(rate);
                const double seconds = live::Timeline::clock();
                const bool uncompressed = quality.uncompressed(seconds);
                encoder.setBitrate(uncompressed ? live::previewBitrate : live::previewAloneBitrate);
                encoder.push(frames.data(), count, rate, at,
                             [&](const std::byte* data, size_t size) { current->sendAudio(data, size); });
                // Counted once the outcome is known, both together, so that the readout never sees one without the other.
                const auto counted = [this](bool exact)
                {
                    std::lock_guard<std::mutex> guard(lock);
                    ++blocksOffered;
                    if (exact) ++blocksUncompressed;
                };
                if (!uncompressed) { counted(false); droppedAt = now(); continue; }
                packet.resize(live::liveHeaderBytes + (size_t) count * 2 * sizeof(float));
                std::memcpy(packet.data(), &wireRate, 4);
                std::memcpy(packet.data() + 4, &at, 8);
                std::memcpy(packet.data() + live::liveHeaderBytes, frames.data(), packet.size() - live::liveHeaderBytes);
                const bool sent = current->sendLive(packet.data(), packet.size(), rate * 2 * sizeof(float), live::liveWindowSeconds);
                counted(sent);
                if (!sent)
                {
                    quality.refused(seconds);
                    droppedAt = now();
                }
                continue;
            }
            if (take.isOpen() && std::abs(take.sampleRate() - rate) > 0.5) finish(); // the project rate changed
            if (!take.add(frames.data(), count, rate))
            {
                capture.active = false;
                std::lock_guard<std::mutex> guard(lock);
                state.error = "Could not write the take to disk.";
                break;
            }
            if (on && listening && current)
            {
                encoder.setBitrate(live::previewBitrate);
                encoder.push(frames.data(), count, rate, at,
                             [&](const std::byte* data, size_t size) { current->sendAudio(data, size); });
            }
        }
        if (streaming)
        {
            std::lock_guard<std::mutex> guard(lock);
            state.liveDropping = droppedAt != 0 && now() - droppedAt < 2000;
            if (!on && capture.ready() == 0 && !capture.active)
            {
                streaming = false;
                encoder.reset();
                state.live = state.liveDropping = false;
                state.status = "Live ended";
            }
        }
        else if (!on && take.isOpen()) finish();
        else if (!on)
        {
            std::lock_guard<std::mutex> guard(lock);
            if (state.recording && !capture.active) { state.recording = false; state.status = "Nothing was recorded. Is your DAW playing audio through the plugin?"; }
        }
        if (take.seconds() >= live::longestTakeSeconds) capture.active = false;

        bool ask = false;
        juce::File next;
        {
            std::lock_guard<std::mutex> guard(lock);
            state.takeSeconds = take.isOpen() ? take.seconds() : state.takeSeconds;
            if (state.phase == Phase::connected && current && current == transfer)
            {
                if (!state.theyAccept && !asked && !declined && (capture.active || !takes.isEmpty())) ask = asked = true;
                if (state.theyAccept && inFlight.isEmpty() && !takes.isEmpty() && !current->isSending())
                {
                    next = takes.getFirst();
                    if (next.existsAsFile()) inFlight = next.getFileName();
                    else { takes.remove(0); next = juce::File(); }
                }
            }
        }
        if (ask) current->startLive();
        if (next != juce::File() && !current->sendClip(next.getFullPathName().toStdString()))
        {
            std::lock_guard<std::mutex> guard(lock);
            inFlight = {};
        }
        juce::Thread::sleep(4);
    }
    // The session is ending: what is still queued is written, so the take stays on disk.
    while (capture.ready() > 0)
    {
        const int count = capture.pop(frames.data(), live::blockFrames, rate);
        if (take.isOpen() && std::abs(take.sampleRate() - rate) < 0.5) take.add(frames.data(), count, take.sampleRate());
    }
    take.close();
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
    state.error = message;
}

void ShareProcessor::hostRoom()
{
    startHost();
    { std::lock_guard<std::mutex> guard(lock); state.viaRoom = true; }
    rendezvous.start([this]
    {
        const auto offer = waitForCode();
        if (offer.isEmpty()) return;
        const auto created = rendezvous.request("/rooms", offer);
        const auto room = juce::JSON::parse(created.body)["room"].toString();
        if (created.status != 201 || room.isEmpty()) return serverProblem("The code server did not answer. Use the long code instead.");
        {
            std::lock_guard<std::mutex> guard(lock);
            state.room = room;
        }
        for (int failures = 0; !rendezvous.stopped();)
        {
            const auto reply = rendezvous.request("/rooms/" + room + "/answer");
            if (reply.status == 200) return applyReply(juce::JSON::parse(reply.body)["code"].toString());
            if (reply.status == 204) { failures = 0; continue; }
            if (reply.status == 404) return serverProblem("That code expired. Cancel and start again.");
            if (++failures >= 3) return serverProblem("Lost the code server. Use the long code instead.");
            juce::Thread::sleep(1000);
        }
    });
}

void ShareProcessor::joinRoom(const juce::String& typed)
{
    if (typed.trim().startsWith("DS1.")) { startJoin(typed.trim()); return; }
    endSession();
    const auto room = typed.toUpperCase().retainCharacters("ABCDEFGHJKMNPQRSTUVWXYZ23456789");
    if (room.length() != 6) { std::lock_guard<std::mutex> guard(lock); state.error = "The code is six letters and numbers."; return; }
    { std::lock_guard<std::mutex> guard(lock); state.lookingUp = true; }
    rendezvous.start([this, room]
    {
        const auto found = rendezvous.request("/rooms/" + room);
        if (rendezvous.stopped()) return;
        const auto theirs = juce::JSON::parse(found.body)["code"].toString();
        std::string sdp;
        if (found.status != 200 || !Transfer::decodeCode(theirs.toStdString(), sdp))
        {
            std::lock_guard<std::mutex> guard(lock);
            state.lookingUp = false;
            state.error = found.status == 404 ? "No such code. Check it, or ask for a new one."
                        : found.status == 409 ? "That code has already been used."
                        : "The code server did not answer.";
            return;
        }
        { std::lock_guard<std::mutex> guard(lock); state.viaRoom = true; state.lookingUp = false; }
        join(theirs);
        const auto answer = waitForCode();
        if (answer.isNotEmpty() && rendezvous.request("/rooms/" + room + "/answer", answer).status != 204)
            serverProblem("Could not send the reply. Send them the long code instead.");
    });
}

void ShareProcessor::useSavedPeople() const
{
    people.use(pairingFile.getSiblingFile(pairingFile.getFileNameWithoutExtension() + "-people.json"));
    account.use(pairingFile.getSiblingFile(pairingFile.getFileNameWithoutExtension() + "-account.json"));
}

void ShareProcessor::setMyName(const juce::String& name) { useSavedPeople(); people.setMyName(name); }

// The request is a session like one started with a short code, left in the box of one person instead.
void ShareProcessor::askToConnect(const juce::String& personId)
{
    useSavedPeople();
    People::Person person;
    for (const auto& p : people.list()) if (p.id == personId) person = p;
    if (person.id.isEmpty()) return;
    startHost();
    {
        std::lock_guard<std::mutex> guard(lock);
        state.viaRoom = true;
        state.asking = person.name.isEmpty() ? juce::String("them") : person.name;
    }
    askAndWait("/rings/" + People::box(person, person.id), person.name.isEmpty() ? juce::String("They") : person.name, {});
}

void ShareProcessor::askUsername(const juce::String& username)
{
    useSavedPeople();
    const auto name = username.trim();
    const auto token = account.token();
    const bool valid = name.isNotEmpty() && name.length() <= People::longestName
                       && name.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
    const auto problem = ! valid ? "Type their Puter username."
                       : token.isEmpty() ? "Sign in first."
                       : name.equalsIgnoreCase(account.snapshot().username) ? "That is your own username." : "";
    if (*problem != 0)
    {
        endSession();
        std::lock_guard<std::mutex> guard(lock);
        state.error = problem;
        return;
    }
    startHost();
    {
        std::lock_guard<std::mutex> guard(lock);
        state.viaRoom = state.askingByName = true;
        state.asking = metByName = name;
    }
    askAndWait("/call/" + name, name, token);
}

// Leaves the request and waits for the answer. A box is its own address; a request to a username is given one.
void ShareProcessor::askAndWait(const juce::String& create, const juce::String& name, const juce::String& session)
{
    rendezvous.start([this, create, name, session]
    {
        const auto over = [&](const juce::String& message)
        {
            if (rendezvous.stopped()) return;
            std::lock_guard<std::mutex> guard(lock);
            askedPath = {};
            state.askOver = true;
            state.error = message;
        };
        const auto offer = waitForCode();
        if (offer.isEmpty()) return;
        const auto expired = [&] { account.expired(); over("Your sign-in expired. Sign in again."); };
        // Set before it is sent, so that a request that is withdrawn at once is still cancelled.
        if (session.isEmpty()) { std::lock_guard<std::mutex> guard(lock); askedPath = create; }
        const auto left = rendezvous.request(create, offer, session);
        if (left.status == 401) return expired();
        const auto id = juce::JSON::parse(left.body)["id"].toString();
        if (left.status != 201 || (session.isNotEmpty() && id.isEmpty())) return over("The code server did not take the request. Use a code instead.");
        const auto path = session.isEmpty() ? create : "/calls/" + id;
        { std::lock_guard<std::mutex> guard(lock); askedPath = path; }
        const auto note = [&](const juce::String& body) { std::lock_guard<std::mutex> guard(lock); state.askingHere = (bool) juce::JSON::parse(body)["here"]; };
        note(left.body);
        for (int failures = 0; !rendezvous.stopped();)
        {
            const auto reply = rendezvous.request(path + "/answer", {}, session);
            const auto answer = juce::JSON::parse(reply.body)["code"].toString();
            if (reply.status == 200 && answer.isEmpty()) { failures = 0; note(reply.body); continue; }
            if (reply.status == 200 && answer == "NO") return over(name + " cannot right now.");
            if (reply.status == 200) { { std::lock_guard<std::mutex> guard(lock); askedPath = {}; } return applyReply(answer); }
            if (reply.status == 401) return expired();
            if (reply.status == 404) return over(name + " did not answer.");
            if (++failures >= 3) return over("Lost the code server. Use a code instead.");
            juce::Thread::sleep(1000);
        }
    });
}

void ShareProcessor::answerRing(bool accept)
{
    Request from;
    {
        std::lock_guard<std::mutex> guard(lock);
        std::swap(from, ring);
        ++boxesSeen;
        if (from.path.isEmpty()) return;
        if (!accept) { outbox.emplace_back(from.path + "/answer", "NO"); return; }
    }
    endSession();
    {
        std::lock_guard<std::mutex> guard(lock);
        state.viaRoom = state.lookingUp = true;
        if (from.byName) metByName = from.name;
    }
    rendezvous.start([this, from]
    {
        { std::lock_guard<std::mutex> guard(lock); state.lookingUp = false; }
        join(from.code);
        const auto answer = waitForCode();
        if (answer.isEmpty()) return;
        const auto status = rendezvous.request(from.path + "/answer", answer, from.byName ? account.token() : juce::String()).status;
        if (status == 204 || rendezvous.stopped()) return;
        std::lock_guard<std::mutex> guard(lock);
        state.askOver = true;
        state.error = status == 404 ? "They stopped asking." : "The code server did not answer.";
    });
}

// Message thread. Requests are looked for only while the window can be seen, so that "open" is true on the other side.
void ShareProcessor::lookForRequests()
{
    juce::String over;
    bool waiting = false;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (state.askOver) over = state.error;
        waiting = state.phase == Phase::idle || state.asking.isNotEmpty();
        if (!waiting && ring.path.isNotEmpty()) { ring = {}; ++boxesSeen; }
    }
    if (over.isNotEmpty())
    {
        endSession();
        std::lock_guard<std::mutex> guard(lock);
        state.error = over;
    }
    boxesWanted = waiting && windowShowing();
    if (!boxesWanted || watching || Rendezvous::server().isEmpty()) return;
    useSavedPeople();
    watching = true;
    boxes.start([this] { watchBoxes(); });
}

void ShareProcessor::watchBoxes()
{
    constexpr int everyMs = 4000, lookForUsernamesMs = 10 * 60 * 1000;
    juce::int64 nextLook = 0;
    for (juce::int64 next = 0; !boxes.stopped(); juce::Thread::sleep(100))
    {
        std::vector<std::pair<juce::String, juce::String>> sending;
        int seen = 0;
        {
            std::lock_guard<std::mutex> guard(lock);
            sending.swap(outbox);
            seen = boxesSeen;
        }
        for (const auto& [path, body] : sending) boxes.request(path, body, path.startsWith("/calls/") ? account.token() : juce::String());
        if (!boxesWanted)
        {
            std::lock_guard<std::mutex> guard(lock);
            ring = {};
            hereNow.clear();
            next = 0;
            continue;
        }
        if (now() < next) continue;
        next = now() + everyMs;
        people.refresh();
        account.refresh();
        // Someone who found me by username. Without a session the answer only says whether the server has usernames, and
        // a server without them counts the question against the few requests a minute that it allows, so it is asked rarely.
        const auto session = account.token();
        Rendezvous::Response inbox;
        if (now() >= nextLook || (session.isNotEmpty() && account.snapshot().offered))
        {
            inbox = boxes.request("/inbox", {}, session);
            account.noteServer(inbox.status);
            if (inbox.status != 0) nextLook = now() + lookForUsernamesMs;
        }
        Request call;
        const auto arrived = juce::JSON::parse(inbox.body); // kept, because the array belongs to it
        if (const auto* calls = arrived["calls"].getArray(); inbox.status == 200 && calls != nullptr && ! calls->isEmpty())
        {
            const auto& first = calls->getReference(0);
            call = {"/calls/" + first["id"].toString(), first["code"].toString(), People::cleanName(first["from"].toString()), true};
        }
        const auto known = people.list();
        if (known.empty())
        {
            std::lock_guard<std::mutex> guard(lock);
            if (seen != boxesSeen) next = 0; // answered meanwhile
            else ring = call;
            continue;
        }
        juce::Array<juce::var> mine, theirs;
        for (const auto& p : known) { mine.add(People::box(p, people.myId())); theirs.add(People::box(p, p.id)); }
        auto* question = new juce::DynamicObject();
        question->setProperty("mine", mine);
        question->setProperty("theirs", theirs);
        const auto reply = boxes.request("/rings/check", juce::JSON::toString(juce::var(question), true));
        const auto json = juce::JSON::parse(reply.body);
        std::lock_guard<std::mutex> guard(lock);
        if (seen != boxesSeen) { next = 0; continue; } // answered meanwhile
        ring = call;
        hereNow.clear();
        if (reply.status != 200) continue;
        for (size_t i = 0; i < known.size(); ++i)
        {
            if (const auto* open = json["here"].getArray(); open != nullptr && open->contains(theirs[(int) i])) hereNow.insert(known[i].id);
            if (const auto* rings = json["rings"].getArray())
                for (const auto& r : *rings)
                    if (ring.path.isEmpty() && r["box"] == mine[(int) i]) ring = {"/rings/" + r["box"].toString(), r["code"].toString(), known[i].name};
        }
    }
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
    const bool saved = pairingFile.existsAsFile();
    useSavedPeople();
    std::lock_guard<std::mutex> guard(lock);
    auto copy = state;
    copy.myName = people.myName();
    copy.rung = ring.path.isNotEmpty();
    copy.ringFrom = ring.name;
    copy.ringByName = ring.byName;
    copy.account = account.snapshot();
    for (const auto& p : people.list()) copy.people.add({p.id, p.name, hereNow.count(p.id) > 0});
    copy.open = state.phase == Phase::connected && transfer && transfer->isOpen();
    copy.takesWaiting = takes.size();
    copy.canReconnect = saved;
    copy.hostStalled = (state.recording || state.live) && incoming.stalled();
    copy.ownOutput = output != nullptr;
    if (copy.open)
    {
        const auto time = now();
        const bool silentAboutVersion = peerFormat == 0 && openedAt != 0 && time - openedAt > introductionMs;
        const bool nothingArrives = state.live && streamingSince != 0 && time - streamingSince > noArrivalMs && !transfer->liveArrived();
        copy.chatUnknown = ! state.theyChat && (openedAt == 0 || time - openedAt < introductionMs);
        if (state.pauseRequest == SessionState::PauseRequest::sent && time - pauseSentAt > pauseAnswerMs)
            copy.pauseRequest = SessionState::PauseRequest::unanswered;
        const auto traffic = transfer->traffic();
        auto& n = copy.network;
        n.sent = traffic.sent; n.received = traffic.received; n.roundTripMs = traffic.roundTripMs;
        n.blocks = blocksOffered; n.uncompressed = blocksUncompressed;
        n.heard = incoming.stream.framesPlayed();
        n.heardPreview = incoming.stream.previewFramesPlayed();
        n.heardMissing = incoming.stream.missingFramesPlayed();
        n.dropouts = incoming.stream.dropouts();
        n.delayMs = incoming.stream.delaySeconds() * 1000.0;
        copy.theyHear = heardAt != 0 && time - heardAt < heardLastsMs;
        copy.hearing = state.listening && incoming.playing();
        copy.liveMismatch = peerFormat != 0 ? peerFormat != Transfer::liveFormat : silentAboutVersion && nothingArrives;
        copy.cannotReport = silentAboutVersion && transfer->liveArrived();
        copy.peerOlder = silentAboutVersion || Updates::isNewer(DAW_SHARE_VERSION, state.peerVersion.isEmpty() ? DAW_SHARE_VERSION : state.peerVersion);
    }
    return copy;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ShareProcessor(); }
