#include "Transfer.h"

#include <openssl/evp.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

namespace
{
constexpr size_t chunkBytes = 60 * 1024;          // below libdatachannel's default 64 KiB message limit
constexpr size_t highWater = 8 * 1024 * 1024;     // sender pauses above this much buffered data
constexpr size_t lowWater = 2 * 1024 * 1024;      // and resumes when it falls below this
const char* const codePrefix = "DS1.";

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
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    Sha256 hash;
    ~Receive() { if (file != nullptr) std::fclose(file); }
};

Transfer::Transfer(Events e, std::string dir) : events(std::move(e)), saveDirectory(std::move(dir)) {}

Transfer::~Transfer()
{
    closing = true;
    drained.notify_all();
    if (sender.joinable()) sender.join();
    if (dc) dc->close();
    if (pc) pc->close();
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
    std::string name = wireName.substr(wireName.find_last_of("/\\") == std::string::npos ? 0 : wireName.find_last_of("/\\") + 1);
    name.erase(std::remove_if(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == ':'; }), name.end());
    if (name.empty() || name == "." || name == "..") name = "received-file";
    return name.substr(0, 200);
}

void Transfer::setup(std::function<void(std::string)> codeReady)
{
    rtc::Configuration config;
    config.iceServers.emplace_back("stun.l.google.com:19302");
    pc = std::make_shared<rtc::PeerConnection>(config);

    pc->onStateChange([this](rtc::PeerConnection::State state) {
        if (closing) return;
        if (state == rtc::PeerConnection::State::Failed)
            fail("Peer unreachable. A direct connection could not be established; no relay is used.");
        else if (state == rtc::PeerConnection::State::Closed || state == rtc::PeerConnection::State::Disconnected)
            { if (events.status) events.status("Disconnected"); }
    });

    pc->onGatheringStateChange([this, codeReady](rtc::PeerConnection::GatheringState state) {
        if (state != rtc::PeerConnection::GatheringState::Complete) return;
        if (auto description = pc->localDescription()) codeReady(encodeCode(std::string(*description)));
    });
}

void Transfer::createOffer(std::function<void(std::string)> codeReady)
{
    setup(std::move(codeReady));
    attach(pc->createDataChannel("files"));
}

void Transfer::acceptOffer(const std::string& offerCode, std::function<void(std::string)> codeReady)
{
    std::string sdp;
    if (!decodeCode(offerCode, sdp)) { fail("That is not a valid code."); return; }
    setup(std::move(codeReady));
    pc->onDataChannel([this](std::shared_ptr<rtc::DataChannel> channel) { attach(channel); });
    pc->setRemoteDescription(rtc::Description(sdp, rtc::Description::Type::Offer));
}

void Transfer::acceptAnswer(const std::string& answerCode)
{
    std::string sdp;
    if (!pc || !decodeCode(answerCode, sdp)) { fail("That is not a valid code."); return; }
    pc->setRemoteDescription(rtc::Description(sdp, rtc::Description::Type::Answer));
}

void Transfer::attach(std::shared_ptr<rtc::DataChannel> channel)
{
    dc = channel;
    dc->setBufferedAmountLowThreshold(lowWater);
    dc->onBufferedAmountLow([this] { drained.notify_all(); });
    dc->onOpen([this] {
        rtc::Candidate local, remote;
        if (pc->getSelectedCandidatePair(&local, &remote)
            && (local.type() == rtc::Candidate::Type::Relayed || remote.type() == rtc::Candidate::Type::Relayed))
        {
            fail("Connection would use a relay and was refused.");
            return;
        }
        const auto kind = [](rtc::Candidate::Type t) {
            switch (t) {
                case rtc::Candidate::Type::Host: return "host";
                case rtc::Candidate::Type::ServerReflexive: return "srflx";
                case rtc::Candidate::Type::PeerReflexive: return "prflx";
                case rtc::Candidate::Type::Relayed: return "relay";
                case rtc::Candidate::Type::Unknown: return "unknown";
            }
        };
        if (events.status) events.status(std::string("Connected directly (") + kind(local.type()) + " to " + kind(remote.type()) + ")");
    });
    dc->onClosed([this] { drained.notify_all(); });
    dc->onMessage([this](rtc::message_variant data) { onMessage(std::move(data)); });
}

bool Transfer::isOpen() const { return dc && dc->isOpen(); }

void Transfer::fail(const std::string& message)
{
    if (events.error) events.error(message);
    drained.notify_all();
}

void Transfer::sendFile(const std::string& path)
{
    if (!isOpen()) { fail("Not connected."); return; }
    if (sender.joinable()) sender.join();
    sender = std::thread([this, path] {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) { fail("Cannot read " + path); return; }
        const uint64_t total = (uint64_t) in.tellg();
        in.seekg(0);
        const std::string name = safeFileName(path);
        dc->send("H|" + std::to_string(total) + "|" + name);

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
                drained.wait(guard, [this] { return closing || !dc->isOpen() || dc->bufferedAmount() < highWater; });
            }
            if (closing || !dc->isOpen()) { fail("Connection lost during send."); return; }
            dc->send(reinterpret_cast<const std::byte*>(buffer.data()), got);
            sent += got;
            if (events.progress) events.progress(true, sent, total, name);
        }
        dc->send("E|" + hash.finish());
    });
}

void Transfer::onMessage(rtc::message_variant data)
{
    if (std::holds_alternative<std::string>(data))
    {
        const auto& text = std::get<std::string>(data);
        if (text.rfind("H|", 0) == 0)
        {
            const auto bar = text.find('|', 2);
            if (bar == std::string::npos) { fail("Malformed header."); return; }
            receive = std::make_unique<Receive>();
            receive->total = std::stoull(text.substr(2, bar - 2));
            receive->name = safeFileName(text.substr(bar + 1));
            std::string path = saveDirectory + "/" + receive->name;
            for (int n = 1; std::ifstream(path).good(); ++n)
            {
                const auto dot = receive->name.find_last_of('.');
                const auto stem = dot == std::string::npos ? receive->name : receive->name.substr(0, dot);
                const auto ext = dot == std::string::npos ? std::string() : receive->name.substr(dot);
                path = saveDirectory + "/" + stem + " (" + std::to_string(n) + ")" + ext;
            }
            receive->path = path;
            receive->file = std::fopen(path.c_str(), "wb");
            if (receive->file == nullptr) { fail("Cannot write " + path); receive.reset(); }
        }
        else if (text.rfind("E|", 0) == 0 && receive)
            finishReceive(text.substr(2));
        return;
    }
    if (!receive || receive->file == nullptr) return;
    const auto& bytes = std::get<rtc::binary>(data);
    if (std::fwrite(bytes.data(), 1, bytes.size(), receive->file) != bytes.size()) { fail("Disk write failed."); receive.reset(); return; }
    receive->hash.add(bytes.data(), bytes.size());
    receive->done += bytes.size();
    if (events.progress) events.progress(false, receive->done, receive->total, receive->name);
}

void Transfer::finishReceive(const std::string& hash)
{
    std::fclose(receive->file);
    receive->file = nullptr;
    const bool ok = receive->done == receive->total && receive->hash.finish() == hash;
    const auto path = receive->path;
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - receive->started).count();
    const double rate = seconds > 0 ? (double) receive->total / 1048576.0 / seconds : 0.0;
    receive.reset();
    if (ok)
    {
        if (events.received) events.received(path);
        if (events.status) events.status("Received and verified at " + std::to_string((int) rate) + " MiB/s");
    }
    else { std::remove(path.c_str()); fail("Received file failed verification and was discarded."); }
}
