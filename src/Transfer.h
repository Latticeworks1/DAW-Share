#pragma once
#include <rtc/rtc.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

// Direct file transfer between two peers. Signaling is two pasted codes (offer, then answer); the codes carry the
// complete session description including the gathered candidates, so IPv6 addresses travel with the code and ICE prefers
// a direct pair. No server or relay is involved apart from STUN. Setup follows libdatachannel's copy-paste example.
// One object is one connection: after it closes, a new object with the same Identity and the same code from the other
// side reconnects.
class Transfer
{
public:
    // Fixed certificate, ICE credentials and UDP port. Left empty, the library generates them per connection.
    struct Identity
    {
        std::string certificatePem, keyPem, ufrag, password;
        uint16_t port = 0;
    };

    enum class Pause { ask, cancel, shown, hidden, agreed };
    struct Events
    {
        std::function<void(const std::string&)> status;
        std::function<void(bool sending, uint64_t done, uint64_t total, const std::string& name)> progress;
        std::function<void(const std::string& path)> received;
        std::function<void(const std::string&)> error;
        // The other side wants to send a file. Nothing is written until respond(true); without a handler it is declined.
        std::function<void(const std::string& name, uint64_t size)> offered;
        std::function<void()> liveOffered;             // they want to stream; answer with respondLive
        std::function<void(bool)> liveAnswered;        // their answer to startLive
        std::function<void(const std::byte*, size_t)> audio;
        std::function<void(const std::byte*, size_t)> pcm; // lossless live audio
        std::function<void()> opened;                  // the connection is ready
        std::function<void()> closed;                  // it failed or ended; reported once
        std::function<void()> left;                    // they disconnected on purpose
        std::function<void(const std::string& name, bool verified)> delivered; // outcome of a sent take
        std::function<void(int liveFormat, const std::string& version)> introduced; // versions before 0.5.3 never do
        std::function<void()> played;                  // they have just played audio of mine
        std::function<void(Pause)> pause;
        std::function<void(const std::string& id, const std::string& number, const std::string& name)> identified;
        std::function<std::string(const std::string& json)> chat; // returns what to answer, or nothing
    };

    Transfer(Events handlers, std::string directory) : Transfer(std::move(handlers), std::move(directory), Identity()) {}
    Transfer(Events events, std::string saveDirectory, Identity identity);
    ~Transfer();

    // Hosting side: produces an offer code, then waits for the answer code.
    void createOffer(std::function<void(std::string)> codeReady);
    void acceptAnswer(const std::string& answerCode);

    // Joining side: consumes an offer code and produces an answer code.
    void acceptOffer(const std::string& offerCode, std::function<void(std::string)> codeReady);

    bool isOpen() const;
    // Streams the file in chunks; returns immediately, progress and errors arrive through Events.
    void sendFile(const std::string& path);

    // The preview travels on a second channel that resends a lost packet for 0.3 s at most. Accepting it also accepts the
    // full WAV takes that follow, without a prompt for each.
    void startLive();
    void respondLive(bool accept);
    void sendAudio(const std::byte* data, size_t size);
    // Live audio travels uncompressed on a third channel that is reliable and unordered. The receiver reports how much
    // has arrived. False means the block was not sent: the channel is missing, or what is in flight already exceeds
    // window seconds plus one round trip at bytesPerSecond. This keeps the queue short, so the preview that shares the
    // connection is not held up behind it.
    bool sendLive(const std::byte* data, size_t size, double bytesPerSecond, double window);
    bool sendClip(const std::string& path); // false if it could not be started
    bool isSending() const { return sending; }

    // The live audio format changes whenever an older version could no longer play it.
    static constexpr int liveFormat = 2;
    void introduce(const std::string& version);
    void reportPlayed();
    // Uncompressed audio of mine has reached a plugin that understands it.
    bool liveArrived() const { return liveAcked > 0; }

    // Totals of the open connection. The round trip is negative until it has been measured.
    struct Traffic { uint64_t sent = 0, received = 0; double roundTripMs = -1.0; };
    Traffic traffic() const;

    // Keeps the other side informed that this one is alive. silentMs is the time since anything arrived from them;
    // it stays zero for a peer that never pings.
    void ping();
    // Asks the other person to pause, or answers such a request. Versions before 0.5.5 ignore it.
    void pause(Pause);
    // What the two need to find each other later without a code; see People.h. Versions before 0.5.7 ignore it.
    void identify(const std::string& id, const std::string& number, const std::string& name);
    // One item of the conversation; the processor decides what it says. False if it could not be sent.
    bool chat(const std::string& json) { return send("CHAT|" + json); }
    static constexpr size_t longestChat = 120000;
    int silentMs() const;
    // Tells the other side that this disconnect is deliberate.
    void leave();

    // Accepts or declines the file most recently offered.
    void respond(bool accept);

    static std::string encodeCode(const std::string& sdp);
    static bool decodeCode(const std::string& code, std::string& sdp);
    static std::string safeFileName(const std::string& wireName);

private:
    void setup(std::function<void(std::string)> codeReady);
    void attach(std::shared_ptr<rtc::DataChannel> channel);
    void attachAudio(std::shared_ptr<rtc::DataChannel> channel);
    void attachLive(std::shared_ptr<rtc::DataChannel> channel);
    bool send(const std::string& control);
    void closed();
    std::shared_ptr<rtc::DataChannel> files() const;
    bool startSending(const std::string& path, bool clip);
    void onMessage(rtc::message_variant data);
    void finishReceive(const std::string& hash);
    void fail(const std::string& message);

    Events events;
    std::string saveDirectory;
    std::shared_ptr<rtc::PeerConnection> pc;
    Identity identity;
    std::shared_ptr<rtc::DataChannel> dc, audioChannel, liveChannel;
    std::mutex audioLock;
    double leastTrip = 1.0e9; // seconds, guarded by audioLock
    mutable std::mutex channelLock; // guards dc
    std::atomic<int64_t> lastHeard {0};
    std::atomic<bool> peerPings {false}, wasOpen {false}, reportedClosed {false};
    std::atomic<bool> listening {false}, takesClips {false};
    std::mutex lock;
    std::condition_variable drained;
    std::thread sender;
    std::atomic<uint64_t> liveSent {0}, liveAcked {0}, liveReceived {0};
    std::atomic<bool> closing {false};
    std::atomic<bool> sending {false};

    struct Receive;
    std::unique_ptr<Receive> receive;
    std::mutex receiveLock;
    enum class Answer { pending, accepted, declined };
    Answer answer = Answer::pending; // guarded by lock
};
