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
// a direct pair. No relay is configured. Setup follows libdatachannel's copy-paste example.
class Transfer
{
public:
    struct Events
    {
        std::function<void(const std::string&)> status;
        std::function<void(bool sending, uint64_t done, uint64_t total, const std::string& name)> progress;
        std::function<void(const std::string& path)> received;
        std::function<void(const std::string&)> error;
        // The other side wants to send a file. Nothing is written until respond(true); without a handler it is declined.
        std::function<void(const std::string& name, uint64_t size)> offered;
    };

    Transfer(Events events, std::string saveDirectory);
    ~Transfer();

    // Hosting side: produces an offer code, then waits for the answer code.
    void createOffer(std::function<void(std::string)> codeReady);
    void acceptAnswer(const std::string& answerCode);

    // Joining side: consumes an offer code and produces an answer code.
    void acceptOffer(const std::string& offerCode, std::function<void(std::string)> codeReady);

    bool isOpen() const;
    // Streams the file in chunks; returns immediately, progress and errors arrive through Events.
    void sendFile(const std::string& path);

    // Accepts or declines the file most recently offered.
    void respond(bool accept);

    static std::string encodeCode(const std::string& sdp);
    static bool decodeCode(const std::string& code, std::string& sdp);
    static std::string safeFileName(const std::string& wireName);

private:
    void setup(std::function<void(std::string)> codeReady);
    void attach(std::shared_ptr<rtc::DataChannel> channel);
    void onMessage(rtc::message_variant data);
    void finishReceive(const std::string& hash);
    void fail(const std::string& message);

    Events events;
    std::string saveDirectory;
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel> dc;
    std::mutex lock;
    std::condition_variable drained;
    std::thread sender;
    std::atomic<bool> closing {false};
    std::atomic<bool> sending {false};

    struct Receive;
    std::unique_ptr<Receive> receive;
    std::mutex receiveLock;
    enum class Answer { pending, accepted, declined };
    Answer answer = Answer::pending; // guarded by lock
};
