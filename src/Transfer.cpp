#include "Transfer.h"

#include <openssl/evp.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <system_error>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace
{
constexpr size_t chunkBytes = 60 * 1024;          // below libdatachannel's default 64 KiB message limit
constexpr size_t highWater = 8 * 1024 * 1024;     // sender pauses above this much buffered data
constexpr size_t lowWater = 2 * 1024 * 1024;      // and resumes when it falls below this
constexpr uint64_t largestTake = 3ull << 30;      // 30 minutes of 32-bit stereo at 192 kHz is 2.6 GiB
const char* const codePrefix = "DS1.";

int64_t milliseconds()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::filesystem::path fromUtf8(const std::string& path) { return std::filesystem::u8path(path); }

FILE* createFile(const std::filesystem::path& path)
{
#ifdef _WIN32
    return _wfopen(path.c_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

class Sha256
{
public:
    Sha256() : ctx(EVP_MD_CTX_new()) { EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr); }
    ~Sha256() { EVP_MD_CTX_free(ctx); }
    void add(const void* data, size_t size) { EVP_DigestUpdate(ctx, data, size); }
    std::string finish()
    {
        unsigned char out[EVP_MAX_MD_SIZE];
        unsigned int length = 0;
        EVP_DigestFinal_ex(ctx, out, &length);
        static const char* hex = "0123456789abcdef";
        std::string text;
        for (unsigned int i = 0; i < length; ++i) { text += hex[out[i] >> 4]; text += hex[out[i] & 15]; }
        return text;
    }
private:
    EVP_MD_CTX* ctx;
};

const char* const b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string base64Encode(const std::string& in)
{
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3)
    {
        const uint32_t v = (uint32_t) (uint8_t) in[i] << 16 | (uint32_t) (uint8_t) in[i + 1] << 8 | (uint32_t) (uint8_t) in[i + 2];
        out += b64[v >> 18]; out += b64[(v >> 12) & 63]; out += b64[(v >> 6) & 63]; out += b64[v & 63];
    }
    if (i + 1 == in.size())
    {
        const uint32_t v = (uint32_t) (uint8_t) in[i] << 16;
        out += b64[v >> 18]; out += b64[(v >> 12) & 63];
    }
    else if (i + 2 == in.size())
    {
        const uint32_t v = (uint32_t) (uint8_t) in[i] << 16 | (uint32_t) (uint8_t) in[i + 1] << 8;
        out += b64[v >> 18]; out += b64[(v >> 12) & 63]; out += b64[(v >> 6) & 63];
    }
    return out;
}

bool base64Decode(const std::string& in, std::string& out)
{
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in)
    {
        const char* p = std::char_traits<char>::find(b64, 64, c);
        if (p == nullptr) return false;
        acc = acc << 6 | (uint32_t) (p - b64);
        bits += 6;
        if (bits >= 8) { bits -= 8; out += (char) ((acc >> bits) & 0xff); }
    }
    return true;
}
}

struct Transfer::Receive
{
    FILE* file = nullptr;
    std::string path, name;
    uint64_t total = 0, done = 0;
    Sha256 hash;
    bool accepted = false, complete = false;
    ~Receive()
    {
        if (file != nullptr) std::fclose(file);
        if (accepted && !complete && !path.empty()) { std::error_code ignored; std::filesystem::remove(fromUtf8(path), ignored); } // never leave a partial file behind
    }
};

Transfer::Transfer(Events e, std::string dir, Identity id)
    : events(std::move(e)), saveDirectory(std::move(dir)), identity(std::move(id)) {}

Transfer::~Transfer()
{
    closing = true;
    // Detach first: resetting waits for a callback in progress, after which none can reach this object.
    if (pc) pc->resetCallbacks();
    auto channel = files();
    if (channel) channel->resetCallbacks();
    {
        std::lock_guard<std::mutex> guard(audioLock);
        if (audioChannel) audioChannel->resetCallbacks();
        if (liveChannel) liveChannel->resetCallbacks();
    }
    drained.notify_all();
    if (sender.joinable()) sender.join();
    if (channel) channel->close();
    {
        std::lock_guard<std::mutex> guard(audioLock);
        if (audioChannel) audioChannel->close();
        if (liveChannel) liveChannel->close();
    }
    if (pc) pc->close();
}

std::shared_ptr<rtc::DataChannel> Transfer::files() const
{
    std::lock_guard<std::mutex> guard(channelLock);
    return dc;
}

void Transfer::closed()
{
    if (reportedClosed.exchange(true)) return;
    drained.notify_all();
    if (events.closed) events.closed();
}

std::string Transfer::encodeCode(const std::string& sdp) { return codePrefix + base64Encode(sdp); }

bool Transfer::decodeCode(const std::string& code, std::string& sdp)
{
    std::string trimmed;
    for (char c : code) if (!std::isspace((unsigned char) c)) trimmed += c;
    if (trimmed.rfind(codePrefix, 0) != 0) return false;
    return base64Decode(trimmed.substr(std::strlen(codePrefix)), sdp) && sdp.find("v=0") == 0;
}

std::string Transfer::safeFileName(const std::string& wireName)
{
    const auto slash = wireName.find_last_of("/\\");
    std::string name = slash == std::string::npos ? wireName : wireName.substr(slash + 1);
    // Control characters and the characters Windows forbids in file names.
    name.erase(std::remove_if(name.begin(), name.end(), [](unsigned char c) { return c < 32 || std::strchr(":<>\"|?*", c) != nullptr; }), name.end());
    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
    if (name.empty()) return "received-file";

    std::string stem = name.substr(0, name.find('.'));
    for (auto& c : stem) c = (char) std::toupper((unsigned char) c);
    const bool device = stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL"
        || (stem.size() == 4 && (stem.rfind("COM", 0) == 0 || stem.rfind("LPT", 0) == 0) && stem[3] >= '1' && stem[3] <= '9');
    if (device) name = "_" + name;

    constexpr size_t limit = 200;
    if (name.size() > limit)
    {
        const auto dot = name.find_last_of('.');
        const std::string ext = dot != std::string::npos && name.size() - dot <= 16 ? name.substr(dot) : std::string();
        size_t keep = limit - ext.size();
        while (keep > 0 && ((unsigned char) name[keep] & 0xc0) == 0x80) --keep; // do not split a UTF-8 character
        name = name.substr(0, keep) + ext;
    }
    return name;
}

void Transfer::setup(std::function<void(std::string)> codeReady)
{
    rtc::Configuration config;
    config.iceServers.emplace_back("stun.l.google.com:19302");
    config.disableAutoNegotiation = true; // the local description is set here, with the saved credentials
    if (identity.port != 0)
    {
        config.portRangeBegin = config.portRangeEnd = identity.port;
        config.certificatePemFile = identity.certificatePem; // a PEM string is accepted as well as a path
        config.keyPemFile = identity.keyPem;
    }
    pc = std::make_shared<rtc::PeerConnection>(config);

    pc->onStateChange([this](rtc::PeerConnection::State state) {
        if (closing) return;
        if (state == rtc::PeerConnection::State::Failed && !wasOpen)
            fail("Peer unreachable. A direct connection could not be established; no relay is used.");
        if (state == rtc::PeerConnection::State::Failed || state == rtc::PeerConnection::State::Closed
            || state == rtc::PeerConnection::State::Disconnected)
            closed();
    });

    pc->onGatheringStateChange([this, codeReady](rtc::PeerConnection::GatheringState state) {
        if (state != rtc::PeerConnection::GatheringState::Complete || !codeReady) return;
        if (auto description = pc->localDescription()) codeReady(encodeCode(std::string(*description)));
    });
}

namespace
{
rtc::LocalDescriptionInit credentials(const Transfer::Identity& identity)
{
    rtc::LocalDescriptionInit init;
    if (!identity.ufrag.empty()) { init.iceUfrag = identity.ufrag; init.icePwd = identity.password; }
    return init;
}
}

void Transfer::createOffer(std::function<void(std::string)> codeReady)
{
    try
    {
        setup(std::move(codeReady));
        attach(pc->createDataChannel("files"));
        // Both kinds of audio carry their position, so a lost packet need not hold back the ones after it. A preview
        // packet is resent only while it can still arrive before the listener needs it.
        rtc::DataChannelInit timed, unordered;
        timed.reliability.maxPacketLifeTime = std::chrono::milliseconds(300);
        unordered.reliability.unordered = true;
        attachAudio(pc->createDataChannel("preview-timed", timed));
        attachLive(pc->createDataChannel("live-timed", unordered));
        pc->setLocalDescription(rtc::Description::Type::Offer, credentials(identity));
    }
    catch (const std::exception& e) { fail(std::string("Could not open a connection: ") + e.what()); closed(); }
}

void Transfer::acceptOffer(const std::string& offerCode, std::function<void(std::string)> codeReady)
{
    std::string sdp;
    if (!decodeCode(offerCode, sdp)) { fail("That is not a valid code."); return; }
    try
    {
        setup(std::move(codeReady));
        pc->onDataChannel([this](std::shared_ptr<rtc::DataChannel> channel) {
            if (channel->label() == "preview-timed") attachAudio(channel);
            else if (channel->label() == "live-timed") attachLive(channel);
            else if (channel->label() == "files") attach(channel); // newer versions may open more channels
        });
        pc->setRemoteDescription(rtc::Description(sdp, rtc::Description::Type::Offer));
        pc->setLocalDescription(rtc::Description::Type::Answer, credentials(identity));
    }
    catch (const std::exception& e) { fail(std::string("Could not open a connection: ") + e.what()); closed(); }
}

void Transfer::acceptAnswer(const std::string& answerCode)
{
    std::string sdp;
    if (!pc || !decodeCode(answerCode, sdp)) { fail("That is not a valid code."); return; }
    try { pc->setRemoteDescription(rtc::Description(sdp, rtc::Description::Type::Answer)); }
    catch (const std::exception& e) { fail(std::string("That reply code cannot be used: ") + e.what()); }
}

void Transfer::attach(std::shared_ptr<rtc::DataChannel> channel)
{
    { std::lock_guard<std::mutex> guard(channelLock); dc = channel; }
    channel->setBufferedAmountLowThreshold(lowWater);
    channel->onBufferedAmountLow([this] { drained.notify_all(); });
    channel->onOpen([this] {
        rtc::Candidate local, remote;
        std::string route = "Connected";
        if (pc->getSelectedCandidatePair(&local, &remote))
        {
            route = "Connected directly";
            const auto address = remote.address();
            if (address) route += address->find(':') != std::string::npos ? " over IPv6" : " over IPv4";
        }
        wasOpen = true;
        lastHeard = milliseconds();
        if (events.status) events.status(route);
        if (events.opened) events.opened();
    });
    channel->onClosed([this] { closed(); });
    channel->onMessage([this](rtc::message_variant data) { onMessage(std::move(data)); });
}

bool Transfer::isOpen() const
{
    const auto channel = files();
    return channel && channel->isOpen();
}

void Transfer::fail(const std::string& message)
{
    if (events.error) events.error(message);
    drained.notify_all();
}

void Transfer::ping() { send("P"); }
void Transfer::introduce(const std::string& version) { send("I|" + std::to_string(liveFormat) + "|" + version); }
void Transfer::reportPlayed() { send("HEARD"); }
void Transfer::identify(const std::string& id, const std::string& number, const std::string& name) { send("ME|" + id + "|" + number + "|" + name); }
void Transfer::pause(Pause what) { send("PAUSE|" + std::to_string((int) what)); }

int Transfer::silentMs() const { return peerPings && wasOpen ? (int) (milliseconds() - lastHeard.load()) : 0; }

void Transfer::leave() { send("BYE"); }

void Transfer::attachAudio(std::shared_ptr<rtc::DataChannel> channel)
{
    std::lock_guard<std::mutex> guard(audioLock);
    audioChannel = channel;
    channel->onMessage([this](rtc::message_variant data) {
        lastHeard = milliseconds();
        if (!listening || !std::holds_alternative<rtc::binary>(data) || !events.audio) return;
        const auto& bytes = std::get<rtc::binary>(data);
        events.audio(bytes.data(), bytes.size());
    });
}

void Transfer::attachLive(std::shared_ptr<rtc::DataChannel> channel)
{
    std::lock_guard<std::mutex> guard(audioLock);
    liveChannel = channel;
    const std::weak_ptr<rtc::DataChannel> back = channel;
    channel->onMessage([this, back](rtc::message_variant data) {
        lastHeard = milliseconds();
        if (!std::holds_alternative<rtc::binary>(data)) return;
        const auto& bytes = std::get<rtc::binary>(data);
        if (bytes.size() == sizeof(uint64_t)) // their report of how much of mine has arrived
        {
            uint64_t total = 0;
            std::memcpy(&total, bytes.data(), sizeof(total));
            if (total > liveAcked) liveAcked = total; // reports may overtake each other; only this thread writes
            return;
        }
        const uint64_t total = liveReceived += bytes.size();
        if (const auto reply = back.lock())
        {
            try { reply->send(reinterpret_cast<const std::byte*>(&total), sizeof(total)); }
            catch (const std::exception&) {} // closing while streaming
        }
        if (!listening || !events.pcm) return;
        events.pcm(bytes.data(), bytes.size());
    });
}

bool Transfer::sendLive(const std::byte* data, size_t size, double bytesPerSecond, double window)
{
    const auto trip = pc ? pc->rtt() : std::nullopt;
    std::lock_guard<std::mutex> guard(audioLock);
    // The shortest round trip: a longer one is a queue on the way, which must not make room for more.
    if (trip && trip->count() > 0) leastTrip = std::min(leastTrip, std::chrono::duration<double>(*trip).count());
    const double seconds = window + (leastTrip < 1.0e9 ? leastTrip : 0.0);
    if (!liveChannel || !liveChannel->isOpen() || (double) (liveSent - liveAcked) > bytesPerSecond * seconds) return false;
    try { liveChannel->send(data, size); liveSent += size; return true; }
    catch (const std::exception&) { return false; } // closing while streaming
}

Transfer::Traffic Transfer::traffic() const
{
    Traffic t;
    if (!pc) return t;
    t.sent = pc->bytesSent();
    t.received = pc->bytesReceived();
    if (const auto trip = pc->rtt()) t.roundTripMs = (double) trip->count();
    return t;
}

bool Transfer::send(const std::string& control)
{
    const auto channel = files();
    if (!channel || !channel->isOpen()) return false;
    try { channel->send(control); return true; }
    catch (const std::exception&) { return false; } // closed between the check and the send
}

void Transfer::startLive() { send("L"); }

void Transfer::respondLive(bool accept)
{
    listening = accept;
    takesClips = accept;
    send(accept ? "LA" : "LR");
}

void Transfer::sendAudio(const std::byte* data, size_t size)
{
    std::lock_guard<std::mutex> guard(audioLock);
    // A backlog means the link cannot keep up; dropping keeps the delay bounded.
    if (!audioChannel || !audioChannel->isOpen() || audioChannel->bufferedAmount() > 32 * 1024) return;
    try { audioChannel->send(data, size); }
    catch (const std::exception&) {} // closing while streaming
}

void Transfer::sendFile(const std::string& path) { startSending(path, false); }
bool Transfer::sendClip(const std::string& path) { return startSending(path, true); }

bool Transfer::startSending(const std::string& path, bool clip)
{
    if (!isOpen()) { fail("Not connected."); return false; }
    if (sending.exchange(true)) { fail("A transfer is already in progress."); return false; }
    // The flag is cleared as the previous sender's last action, so this join returns without waiting for a transfer.
    if (sender.joinable()) sender.join();
    sender = std::thread([this, path, clip] {
        struct ClearFlag { std::atomic<bool>& flag; ~ClearFlag() { flag = false; } } clear {sending};
        std::ifstream in(fromUtf8(path), std::ios::binary | std::ios::ate);
        if (!in) { fail("Cannot read " + path); return; }
        const uint64_t total = (uint64_t) in.tellg();
        in.seekg(0);
        const std::string name = safeFileName(path);
        {
            std::lock_guard<std::mutex> guard(lock);
            answer = Answer::pending;
        }
        const auto channel = files();
        if (!send(std::string(clip ? "C|" : "H|") + std::to_string(total) + "|" + name)) return;
        if (events.status) events.status("Waiting for them to accept " + name);
        {
            std::unique_lock<std::mutex> guard(lock);
            while (answer == Answer::pending && !closing && channel->isOpen())
                drained.wait_for(guard, std::chrono::milliseconds(200));
            if (answer != Answer::accepted)
            {
                const bool declined = answer == Answer::declined;
                guard.unlock();
                if (declined)
                {
                    if (events.status) events.status("They declined " + name);
                    if (clip && events.delivered) events.delivered(name, false);
                }
                else if (!closing) fail("Connection lost before they answered.");
                return;
            }
        }
        if (events.status) events.status("Sending " + name);

        Sha256 hash;
        std::vector<char> buffer(chunkBytes);
        uint64_t sent = 0;
        while (sent < total && !closing)
        {
            in.read(buffer.data(), (std::streamsize) std::min<uint64_t>(chunkBytes, total - sent));
            const auto got = (size_t) in.gcount();
            if (got == 0) { fail("Read failed on " + name); return; }
            hash.add(buffer.data(), got);
            {
                std::unique_lock<std::mutex> guard(lock);
                while (!closing && channel->isOpen() && channel->bufferedAmount() >= highWater)
                    drained.wait_for(guard, std::chrono::milliseconds(200));
            }
            if (closing) return;
            bool delivered = channel->isOpen();
            try { if (delivered) channel->send(reinterpret_cast<const std::byte*>(buffer.data()), got); }
            catch (const std::exception&) { delivered = false; }
            if (!delivered) { fail("Connection lost during send."); return; }
            sent += got;
            if (events.progress) events.progress(true, sent, total, name);
        }
        if (send("E|" + hash.finish()) && events.status) events.status("Sent " + name);
    });
    return true;
}

void Transfer::onMessage(rtc::message_variant data)
{
    lastHeard = milliseconds();
    if (std::holds_alternative<std::string>(data))
    {
        const auto& text = std::get<std::string>(data);
        if (text == "P") peerPings = true;
        else if (text == "HEARD") { if (events.played) events.played(); }
        else if (text.rfind("ME|", 0) == 0)
        {
            // Two fields of 32 characters, then the name.
            if (text.size() >= 69 && text.size() < 400 && text[35] == '|' && text[68] == '|' && events.identified)
                events.identified(text.substr(3, 32), text.substr(36, 32), text.substr(69));
        }
        else if (text.rfind("PAUSE|", 0) == 0)
        {
            if (text.size() == 7 && text[6] >= '0' && text[6] <= '4' && events.pause) events.pause((Pause) (text[6] - '0'));
        }
        else if (text.rfind("CHAT|", 0) == 0)
        {
            if (text.size() > longestChat || !events.chat) return;
            const auto reply = events.chat(text.substr(5));
            if (!reply.empty()) chat(reply);
        }
        else if (text.rfind("I|", 0) == 0)
        {
            const auto bar = text.find('|', 2);
            int format = 0;
            if (bar == std::string::npos || std::from_chars(text.data() + 2, text.data() + bar, format).ec != std::errc()) return;
            if (events.introduced) events.introduced(format, text.substr(bar + 1, 16));
        }
        else if (text == "BYE") { if (events.left) events.left(); }
        else if (text.rfind("V|", 0) == 0 || text.rfind("X|", 0) == 0)
        {
            if (events.delivered) events.delivered(text.substr(2), text[0] == 'V');
        }
        else if (text == "A" || text == "R")
        {
            {
                std::lock_guard<std::mutex> guard(lock);
                answer = text == "A" ? Answer::accepted : Answer::declined;
            }
            drained.notify_all();
        }
        else if (text == "L") { if (events.liveOffered) events.liveOffered(); else respondLive(false); }
        else if (text == "LA" || text == "LR") { if (events.liveAnswered) events.liveAnswered(text == "LA"); }
        else if (text.rfind("H|", 0) == 0 || text.rfind("C|", 0) == 0)
        {
            const auto bar = text.find('|', 2);
            if (bar == std::string::npos) { fail("Malformed header."); return; }
            const std::string sizeField = text.substr(2, bar - 2);
            uint64_t total = 0;
            const auto parsed = std::from_chars(sizeField.data(), sizeField.data() + sizeField.size(), total);
            if (parsed.ec != std::errc() || parsed.ptr != sizeField.data() + sizeField.size()) { fail("Malformed header."); return; }
            const std::string name = safeFileName(text.substr(bar + 1));
            {
                std::lock_guard<std::mutex> guard(receiveLock);
                receive = std::make_unique<Receive>();
                receive->total = total;
                receive->name = name;
            }
            if (text[0] == 'C')
            {
                // Only WAV files of a clip's size go through without a prompt, and only while streaming is accepted.
                const bool wav = name.size() > 4 && name.compare(name.size() - 4, 4, ".wav") == 0;
                respond(takesClips && wav && total <= largestTake);
            }
            else if (events.offered) events.offered(name, total);
            else respond(false);
        }
        else if (text.rfind("E|", 0) == 0)
            finishReceive(text.substr(2));
        return;
    }

    const auto& bytes = std::get<rtc::binary>(data);
    std::string problem, name;
    uint64_t done = 0, total = 0;
    {
        std::lock_guard<std::mutex> guard(receiveLock);
        if (!receive || !receive->accepted || receive->file == nullptr) return; // unaccepted data is dropped
        if (bytes.size() > receive->total - receive->done) problem = "The sender sent more than it announced; the file was discarded.";
        else if (std::fwrite(bytes.data(), 1, bytes.size(), receive->file) != bytes.size()) problem = "Disk write failed.";
        if (!problem.empty()) receive.reset();
        else
        {
            receive->hash.add(bytes.data(), bytes.size());
            receive->done += bytes.size();
            done = receive->done; total = receive->total; name = receive->name;
        }
    }
    if (!problem.empty()) { fail(problem); return; }
    if (events.progress) events.progress(false, done, total, name);
}

void Transfer::respond(bool accept)
{
    std::string problem;
    {
        std::lock_guard<std::mutex> guard(receiveLock);
        if (!receive || receive->accepted) return;
        if (accept)
        {
            std::string path = saveDirectory + "/" + receive->name;
            const auto dot = receive->name.find_last_of('.');
            const auto stem = dot == std::string::npos ? receive->name : receive->name.substr(0, dot);
            const auto ext = dot == std::string::npos ? std::string() : receive->name.substr(dot);
            for (int n = 1; std::ifstream(fromUtf8(path)).good(); ++n)
                path = saveDirectory + "/" + stem + " (" + std::to_string(n) + ")" + ext;
            receive->file = createFile(fromUtf8(path));
            if (receive->file == nullptr) { problem = "Cannot write " + path; accept = false; receive.reset(); }
            else { receive->path = path; receive->accepted = true; }
        }
        else receive.reset();
    }
    send(accept ? "A" : "R");
    if (!problem.empty()) fail(problem);
}

void Transfer::finishReceive(const std::string& hash)
{
    std::string path, name;
    bool ok = false;
    {
        std::lock_guard<std::mutex> guard(receiveLock);
        if (!receive || !receive->accepted || receive->file == nullptr) return;
        const bool closed = std::fclose(receive->file) == 0;
        receive->file = nullptr;
        ok = closed && receive->done == receive->total && receive->hash.finish() == hash;
        receive->complete = ok;
        path = receive->path;
        name = receive->name;
        receive.reset();
    }
    send(std::string(ok ? "V|" : "X|") + name); // the sender keeps a take until this arrives
    if (ok) { if (events.received) events.received(path); }
    else fail("Received file failed verification and was discarded.");
}
