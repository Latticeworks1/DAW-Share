#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Account.h"
#include "Chat.h"
#include "LinkAudio.h"
#include "Playback.h"
#include "Live.h"
#include "Pairing.h"
#include "People.h"
#include "Rendezvous.h"
#include "Transfer.h"
#include <set>

// The processor owns the session so that it continues while the host closes and reopens the editor. A session outlives
// its connections: when one is lost, both sides keep making new ones from the saved pairing until they meet again or
// this side disconnects. Connection callbacks only record what happened; the supervisor thread acts on it, so a
// connection is never destroyed from one of its own callbacks.
class ShareProcessor final : public juce::AudioProcessor,
                             private juce::Timer
{
public:
    enum class Phase { idle, awaitingReply, connecting, connected };

    struct SessionState
    {
        Phase phase = Phase::idle;
        bool hosting = false;
        bool reconnecting = false;  // this pairing has been connected before
        bool theyLeft = false;      // their last disconnect was deliberate
        bool canReconnect = false;  // a saved pairing exists
        juce::String room;          // short code shown by the host
        bool viaRoom = false;       // this connection is being set up with a short code
        bool serverFailed = false;  // fall back to the long pasted codes
        bool lookingUp = false;     // a typed short code is being fetched
        bool slow = false;          // connecting has taken long enough to need explaining
        juce::String status;        // the latest event; what the session is doing is read from the fields above
        juce::String code, error, name, receivedPath;
        bool open = false, sending = false;
        uint64_t done = 0, total = 0;
        juce::String route;         // how the open connection travels, e.g. "Connected directly over IPv6"
        bool peerKnown = false, peerHasIPv6 = false; // read from the addresses in their connection description
        bool hostStalled = false;   // I am streaming or recording and the DAW has stopped calling the plugin
        bool ownOutput = false;     // their audio is playing on the computer's output instead of through the DAW
        bool recording = false;
        bool live = false;          // my input is being streamed, uncompressed
        bool liveDropping = false;  // their connection cannot keep up
        double takeSeconds = 0.0;
        int takesWaiting = 0;       // recorded here and not yet confirmed by them
        bool theyAccept = false;    // they agreed to hear me and to receive my takes
        bool theyHear = false;      // their plugin reports that it is playing my audio
        bool cannotReport = false;  // my audio reaches them, but their version cannot say whether it plays
        bool hearing = false;       // their audio is playing here
        bool liveMismatch = false;  // their version cannot exchange live audio with this one
        juce::String peerVersion;   // empty until they say; versions before 0.5.3 never do
        bool peerOlder = false;
        bool liveOffered = false, listening = false; // theirs
        bool pauseAsked = false;                     // they are asking me to pause
        // What became of my request that they pause.
        enum class PauseRequest { none, sent, unanswered, shown, hidden } pauseRequest = PauseRequest::none;
        juce::StringArray clips;                  // received files, newest first
        juce::String offerName; // non-empty while a file is waiting to be accepted
        uint64_t offerSize = 0;
        // People this computer has connected with, most recent first, and requests to connect that need no code.
        struct Contact { juce::String id, name; bool here = false; }; // here: their DAW Share window is open
        juce::Array<Contact> people;
        juce::String myName;
        juce::String asking;                      // whom I am asking; empty when I am not
        bool askingHere = false;
        bool askingByName = false;                // by username, so whether their window is open is not known
        bool askOver = false;                     // they declined or did not answer; error says which
        bool rung = false;                        // somebody is asking me
        juce::String ringFrom;
        bool ringByName = false;                  // someone who found me by username, not one of the people above
        Account::State account;
        bool theyChat = false;                    // their version has the chat; none before 0.5.8 does
        bool chatUnknown = false;                 // connected so recently that they may not have said
        int chatVersion = 0;                      // changes with every change to messages()
        int chatUnread = 0;
        juce::String chatLatest;                  // the last message of theirs, on one line
        // Running totals for the network readout, which shows how they change over a second.
        struct Network
        {
            uint64_t sent = 0, received = 0;                     // bytes, everything on the connection
            uint64_t blocks = 0, uncompressed = 0;               // of my audio: offered, and sent uncompressed
            uint64_t heard = 0, heardPreview = 0, heardMissing = 0; // frames of their audio
            uint64_t dropouts = 0;
            double roundTripMs = -1.0, delayMs = 0.0;
        } network;
    };

    ShareProcessor();
    ~ShareProcessor() override;
    const juce::String getName() const override { return "DAW Share"; }
    void prepareToPlay(double sampleRate, int) override { hostRate = sampleRate; }
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlockBypassed;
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
    void startJoin(const juce::String& offerCode); // the code of the saved pairing reconnects it
    void applyReply(const juce::String& answerCode);
    void reconnect();                               // from the saved pairing, after this side disconnected
    // Short-code versions of the first exchange, used when a code server is configured.
    void hostRoom();
    void joinRoom(const juce::String& typed);       // a pasted long code is accepted as well
    void askToConnect(const juce::String& personId);
    void askUsername(const juce::String& username); // someone this computer has not connected with
    void answerRing(bool accept);
    void setMyName(const juce::String&);
    void sendFile(const juce::File&);
    void respondToOffer(bool accept);
    void startRecording();
    void stopRecording();
    void startLive();
    void stopLive();
    void respondToLive(bool accept); // also used to stop listening
    void askToPause();
    void cancelPauseRequest();
    void agreeToPause();             // the request leaves my screen and they are told
    mutable Account account;         // the username that others can reach me by
    bool say(const juce::String& text); // false if there is nobody to send it to; the text then stays with the caller
    void sayAgain(int number);       // a message that did not arrive
    void readChat();                 // everything received has been seen
    std::vector<chat::Message> messages() const;
    bool showChat = false;           // like showNetwork
    bool showNetwork = false;        // the readout is open; kept here because the host may recreate the editor
    bool canStream = true;           // false in the standalone app, which has no input
    void endSession();               // disconnect; the pairing and the list of received files stay
    void dismissMessage();           // the user has moved on from the last event or problem
    SessionState snapshot() const;
    static juce::File receiveFolder();
    juce::File pairingFile = Pairing::defaultFile();
    // Incoming audio, and where it goes while the DAW is not calling. The two functions are replaced by tests.
    playback::Incoming incoming;
    std::function<std::unique_ptr<playback::Output>(juce::String& error)> openOutput = [this](juce::String& error)
    {
        auto device = std::make_unique<playback::DeviceOutput>(incoming);
        error = device->open();
        if (error.isNotEmpty()) device.reset();
        return std::unique_ptr<playback::Output>(std::move(device));
    };
    // Whether the person here can see the plugin window. Replaced by tests.
    std::function<bool()> windowShowing = [this] { return window != nullptr && window->isShowing(); };
    std::function<void(SessionState&)> staged; // for tests: what the window is told in place of what is happening
    // On Windows the DAW must find its device free when it comes to the front again, so it has to be elsewhere.
    std::function<bool()> hostAway = []
    {
       #if JUCE_WINDOWS
        return !juce::Process::isForegroundProcess();
       #else
        return true;
       #endif
    };

    // Looks up what a link that I send leads to. Replaced by tests.
    std::function<chat::Card(const juce::String& url)> lookUpLink = [this](const juce::String& url)
    {
        return chat::lookUp(url, [this](const juce::URL& address, size_t limit) { return previews.read(address, limit); });
    };

private:
    std::string heard(int connection, const juce::String& json);
    void deliver(const chat::Message&);
    void failUndelivered();          // call with the lock held
    void lookUpLinks();
    void timerCallback() override; // opens and closes the own output, and reports whether a pause request can be seen
    void reportPauseSeen();
    void lookForRequests();
    void watchBoxes();
    void useSavedPeople() const;
    void askAndWait(const juce::String& create, const juce::String& name, const juce::String& session);
    std::shared_ptr<Transfer> makeTransfer(const Transfer::Identity&);
    std::shared_ptr<Transfer> link() const;
    void startSupervisor();
    void supervise();
    void connected();
    void lost();
    void attempt();
    void recordLoop();
    void beginCapture(bool streaming);
    void stopThreads();
    void notePeer(const juce::String& theirCode);
    void join(const juce::String& offerCode);
    juce::String waitForCode();
    void serverProblem(const juce::String& message);

    mutable std::mutex lock;
    SessionState state;
    Pairing pairing;                    // guarded by lock
    std::shared_ptr<Transfer> transfer; // guarded by lock; released only on the message, supervisor or recorder thread
    int generation = 0;                 // of the current transfer; guarded by lock
    juce::int64 openedAt = 0, heardAt = 0, streamingSince = 0; // guarded by lock
    juce::int64 pauseSentAt = 0;        // guarded by lock
    juce::Component::SafePointer<juce::Component> window; // the latest editor; message thread
    juce::String myNumber;              // of this connection, for the secret; guarded by lock
    People::Person met;                 // guarded by lock; secret holds their number until it is saved
    struct Request { juce::String path, code, name; bool byName = false; } ring; // guarded by lock
    juce::String askedPath;             // where my request is on the server; guarded by lock
    juce::String metByName;             // the username this session began with, for someone who gave no name; guarded by lock
    std::set<juce::String> hereNow;     // ids, guarded by lock
    std::vector<std::pair<juce::String, juce::String>> outbox; // path and body; guarded by lock
    std::vector<chat::Message> talk;    // oldest first; guarded by lock
    juce::String talkingWith;           // the id of the person it is with; guarded by lock
    int nextMessage = juce::Random::getSystemRandom().nextInt(1 << 30); // so that numbers do not repeat after a restart
    std::vector<std::pair<int, juce::String>> linksWanted; // message and link; guarded by lock
    bool lookingUpLinks = false;        // guarded by lock
    std::vector<std::string> cards;     // previews to send, by the supervisor; guarded by lock
    int boxesSeen = 0;                  // changes when a check under way is out of date; guarded by lock
    int pauseReported = -1;             // guarded by lock; whether they were told it is visible, -1 before the first report
    int peerFormat = 0;                 // guarded by lock; 0 until they say
    bool openedFlag = false, closedFlag = false, asked = false, declined = false; // guarded by lock
    juce::Array<juce::File> takes;      // waiting to be confirmed; guarded by lock
    juce::String inFlight;              // the take being sent; guarded by lock
    juce::int64 nextAttempt = 0, lastPing = 0, tryingSince = 0; // guarded by lock

    live::Capture capture;
    live::PreviewDecoder preview {incoming.stream};
    std::unique_ptr<playback::Output> output; // message thread
    juce::uint32 retryOutputAt = 0;             // message thread
    std::atomic<bool> streaming {false}; // what is captured goes out live and is not written to a take
    std::atomic<bool> newCapture {false};
    std::atomic<uint64_t> blocksOffered {0}, blocksUncompressed {0};
    std::atomic<double> hostRate {0.0};
    std::thread supervisor, recorder;
    std::atomic<bool> quit {false};
    mutable People people;
    std::atomic<bool> boxesWanted {false}, watching {false};
    Rendezvous previews;   // looks up links
    Rendezvous boxes;      // looks for requests while the window is open and there is no connection
    Rendezvous rendezvous; // stopped first by endSession, because its job starts connections
public:
    LinkAudio linkAudio; // last, so that its thread has ended before anything it uses is gone
private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ShareProcessor)
};
