// Runs two Transfer peers in one process, exchanges the pasted codes, sends a file and checks it arrives intact.
#include "Transfer.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

#include <openssl/evp.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::cerr << "FAIL line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

static std::string fileHash(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    EVP_DigestInit_ex(context, EVP_sha256(), nullptr);
    std::vector<char> buffer(1 << 20);
    while (in.read(buffer.data(), (std::streamsize) buffer.size()) || in.gcount() > 0)
        EVP_DigestUpdate(context, buffer.data(), (size_t) in.gcount());
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    EVP_DigestFinal_ex(context, digest, &length);
    EVP_MD_CTX_free(context);
    std::string hex;
    for (unsigned int i = 0; i < length; ++i) { char byte[3]; std::snprintf(byte, sizeof byte, "%02x", digest[i]); hex += byte; }
    return hex;
}

int main(int argc, char** argv)
{
    const uint64_t megabytes = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 200;

    CHECK(Transfer::safeFileName("../../etc/passwd") == "passwd");
    CHECK(Transfer::safeFileName("C:\\x\\kick.wav") == "kick.wav");
    CHECK(Transfer::safeFileName("..") == "received-file");
    CHECK(Transfer::safeFileName("what?*<.wav") == "what.wav");
    CHECK(Transfer::safeFileName("con.wav") == "_con.wav");
    const auto longName = Transfer::safeFileName(std::string(300, 'a') + ".wav");
    CHECK(longName.size() == 200 && longName.substr(196) == ".wav");
    std::string sdp;
    CHECK(!Transfer::decodeCode("garbage", sdp));
    CHECK(Transfer::decodeCode(Transfer::encodeCode("v=0\r\nabc"), sdp) && sdp == "v=0\r\nabc");

    const fs::path root = fs::temp_directory_path() / "transfer_test";
    fs::remove_all(root);
    fs::create_directories(root / "in");
    fs::create_directories(root / "out");
    const fs::path source = root / "in" / fs::u8path("stem \xc3\xa9 01.wav");
    {
        std::ofstream f(source, std::ios::binary);
        std::mt19937_64 rng(7);
        std::vector<uint64_t> block(131072); // 1 MiB
        for (uint64_t i = 0; i < megabytes; ++i)
        {
            for (auto& v : block) v = rng();
            f.write(reinterpret_cast<const char*>(block.data()), (std::streamsize) (block.size() * sizeof(uint64_t)));
        }
    }

    std::promise<std::string> offer, answer, received;
    std::promise<uint64_t> asked;
    std::atomic<int> busy {0}, offers {0};
    std::atomic<bool> declined {false};
    Transfer host({[&](const std::string& s) { std::cout << "host: " << s << "\n"; if (s.find("They declined") == 0) declined = true; }, nullptr, nullptr,
                   [&](const std::string& e)
                   {
                       if (e == "A transfer is already in progress.") ++busy;
                       else std::cerr << "host error: " << e << "\n";
                   }, nullptr},
                  (root / "unused").string());
    Transfer guest({[](const std::string& s) { std::cout << "guest: " << s << "\n"; }, nullptr,
                    [&](const std::string& path) { received.set_value(path); },
                    [](const std::string& e) { std::cerr << "guest error: " << e << "\n"; },
                    [&](const std::string& name, uint64_t size)
                    {
                        CHECK(name == "stem \xc3\xa9 01.wav");
                        if (++offers == 2) asked.set_value(size);
                    }},
                   (root / "out").u8string());

    host.createOffer([&](std::string code) { offer.set_value(code); });
    auto offerFuture = offer.get_future();
    CHECK(offerFuture.wait_for(20s) == std::future_status::ready);
    const auto offerCode = offerFuture.get();
    std::cout << "offer code length " << offerCode.size() << "\n";

    guest.acceptOffer(offerCode, [&](std::string code) { answer.set_value(code); });
    auto answerFuture = answer.get_future();
    CHECK(answerFuture.wait_for(20s) == std::future_status::ready);
    const auto answerCode = answerFuture.get();
    std::cout << "answer code length " << answerCode.size() << "\n";
    host.acceptAnswer(answerCode);

    for (int i = 0; i < 300 && !(host.isOpen() && guest.isOpen()); ++i) std::this_thread::sleep_for(100ms);
    CHECK(host.isOpen() && guest.isOpen());

    // First offer is declined: the sender is told and nothing is written.
    host.sendFile(source.u8string());
    for (int i = 0; i < 100 && offers.load() < 1; ++i) std::this_thread::sleep_for(100ms);
    CHECK(offers.load() == 1);
    guest.respond(false);
    for (int i = 0; i < 100 && !declined; ++i) std::this_thread::sleep_for(100ms);
    CHECK(declined);
    CHECK(fs::is_empty(root / "out"));
    std::this_thread::sleep_for(200ms);

    const auto begin = std::chrono::steady_clock::now();
    host.sendFile(source.u8string());
    // The first transfer is still streaming, so this second request must be refused without disturbing it.
    host.sendFile(source.u8string());
    CHECK(busy.load() == 1);
    auto askedFuture = asked.get_future();
    CHECK(askedFuture.wait_for(10s) == std::future_status::ready);
    CHECK(askedFuture.get() == fs::file_size(source));
    std::this_thread::sleep_for(500ms);
    CHECK(fs::is_empty(root / "out")); // nothing is written before acceptance
    guest.respond(true);
    auto receivedFuture = received.get_future();
    const bool arrived = receivedFuture.wait_for(600s) == std::future_status::ready;
    CHECK(arrived);
    if (arrived)
    {
        const auto path = receivedFuture.get();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        std::cout << "received the file in " << seconds << " s, " << (double) megabytes / seconds << " MiB/s\n";
        CHECK(fs::file_size(fs::u8path(path)) == fs::file_size(source));
        CHECK(fileHash(fs::u8path(path)) == fileHash(source));
        CHECK(fs::u8path(path).filename() == source.filename());
    }
    fs::remove_all(root);
    std::cout << (failures == 0 ? "transfer test passed\n" : "transfer test FAILED\n");
    return failures;
}
