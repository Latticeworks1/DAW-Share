// Drives two ShareProcessor instances through the same calls the editor makes: host, join, reply, send, receive.
#include "PluginProcessor.h"
#include <juce_cryptography/juce_cryptography.h>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::cerr << "FAIL line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

template <typename Predicate>
static bool waitFor(Predicate predicate, int seconds)
{
    for (int i = 0; i < seconds * 20; ++i)
    {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return predicate();
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("processor_test_" + juce::Uuid().toString());
    folder.createDirectory();
    const auto source = folder.getChildFile("bass loop.wav");
    {
        juce::MemoryBlock data(8 * 1024 * 1024);
        juce::Random random(11);
        for (size_t i = 0; i < data.getSize(); ++i) data[i] = (char) random.nextInt(256);
        source.replaceWithData(data.getData(), data.getSize());
    }

    ShareProcessor host, guest;
    host.pairingFile = folder.getChildFile("host.json"); // never the user's saved pairing
    guest.pairingFile = folder.getChildFile("guest.json");
    host.startHost();
    CHECK(waitFor([&] { return host.snapshot().code.isNotEmpty(); }, 20));
    guest.startJoin(host.snapshot().code);
    CHECK(waitFor([&] { return guest.snapshot().code.isNotEmpty(); }, 20));
    host.applyReply(guest.snapshot().code);
    CHECK(waitFor([&] { return host.snapshot().open && guest.snapshot().open; }, 30));

    host.sendFile(source);
    CHECK(waitFor([&] { return guest.snapshot().offerName.isNotEmpty(); }, 10));
    CHECK(guest.snapshot().offerName == "bass loop.wav");
    CHECK(guest.snapshot().offerSize == (uint64_t) source.getSize());
    CHECK(guest.snapshot().receivedPath.isEmpty());

    // Optional picture of the real prompt: DAW_SHARE_SNAPSHOT=/path/to.png
    const auto snapshotPath = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT", {});
    if (snapshotPath.isNotEmpty())
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(guest.createEditor());
        juce::MessageManager::getInstance()->runDispatchLoopUntil(500);
        const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f);
        juce::File file(snapshotPath);
        file.deleteFile();
        juce::FileOutputStream out(file);
        CHECK(juce::PNGImageFormat().writeImageToStream(image, out));
    }
    CHECK(host.snapshot().peerKnown && guest.snapshot().peerKnown);
    CHECK(host.snapshot().route.startsWith("Connected directly"));
    guest.respondToOffer(true);
    CHECK(waitFor([&] { return guest.snapshot().receivedPath.isNotEmpty(); }, 60));
    const juce::File received(guest.snapshot().receivedPath);
    CHECK(received.existsAsFile());
    CHECK(received.getSize() == source.getSize());
    CHECK(received.getParentDirectory() == ShareProcessor::receiveFolder());
    CHECK(juce::SHA256(received).toHexString() == juce::SHA256(source).toHexString());
    CHECK(host.snapshot().error.isEmpty() && guest.snapshot().error.isEmpty());

    // A take: a 440 Hz tone goes into the host at 48 kHz, the guest hears the preview at 44.1 kHz, then gets the WAV.
    {
        host.prepareToPlay(48000.0, 480);
        guest.prepareToPlay(44100.0, 441);
        const int before = guest.snapshot().clips.size();
        double phase = 0.0;
        juce::MidiBuffer midi;
        std::vector<float> heard;
        const auto run = [&](int blocks) // 10 ms of audio per block, in real time
        {
            auto next = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b)
            {
                juce::AudioBuffer<float> out(2, 480), in(2, 441);
                for (int i = 0; i < 480; ++i, phase += juce::MathConstants<double>::twoPi * 440.0 / 48000.0)
                    for (int ch = 0; ch < 2; ++ch) out.setSample(ch, i, 0.5f * (float) std::sin(phase));
                host.processBlock(out, midi);
                in.clear();
                guest.processBlock(in, midi);
                heard.insert(heard.end(), in.getReadPointer(0), in.getReadPointer(0) + 441);
                std::this_thread::sleep_until(next += std::chrono::milliseconds(10));
            }
        };
        const auto loudest = [&] { float peak = 0; for (auto v : heard) peak = std::max(peak, std::abs(v)); return peak; };

        host.startRecording();
        CHECK(waitFor([&] { return guest.snapshot().liveOffered; }, 10));
        run(30);
        CHECK(loudest() == 0.0f); // nothing is heard before they accept
        guest.respondToLive(true);
        CHECK(waitFor([&] { return host.snapshot().theyAccept; }, 10));
        heard.clear();
        run(200);
        int crossings = 0, audible = 0;
        for (size_t i = 44101; i < heard.size(); ++i) // the second second, after the cushion has filled
        {
            crossings += heard[i - 1] < 0.0f && heard[i] >= 0.0f;
            audible += std::abs(heard[i]) > 0.01f;
        }
        const double seconds = (double) (heard.size() - 44101) / 44100.0;
        std::cout << "heard peak " << loudest() << ", " << crossings / seconds << " Hz, audible "
                  << 100.0 * audible / (double) (heard.size() - 44101) << " percent\n";
        CHECK(loudest() > 0.35f && loudest() < 0.65f);
        CHECK(std::abs(crossings / seconds - 440.0) < 6.0);
        CHECK(audible > (int) ((heard.size() - 44101) * 9 / 10));
        host.stopRecording();
        CHECK(waitFor([&] { return guest.snapshot().clips.size() == before + 1 && host.snapshot().takesWaiting == 0; }, 30));
        const juce::File clip(guest.snapshot().clips[0]);
        const juce::File mine = ShareProcessor::receiveFolder().getChildFile("My takes").getChildFile(clip.getFileName());
        CHECK(mine.existsAsFile());
        CHECK(juce::SHA256(clip).toHexString() == juce::SHA256(mine).toHexString());
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(clip.createInputStream().release(), true));
            CHECK(reader != nullptr);
            if (reader != nullptr)
            {
                const double length = (double) reader->lengthInSamples / reader->sampleRate;
                std::cout << "take " << clip.getFileName() << " " << length << " s at " << reader->sampleRate << " Hz\n";
                CHECK(reader->sampleRate == 48000.0);
                CHECK(length > 2.0 && length < 2.6); // 2.3 s recorded
            }
        }
        if (const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_LIVE", {}); path.isNotEmpty())
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor(guest.createEditor());
            juce::MessageManager::getInstance()->runDispatchLoopUntil(500);
            juce::File file(path); file.deleteFile();
            juce::FileOutputStream out(file);
            CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
        }
        clip.deleteFile();
        mine.deleteFile();

        // Live at equal rates is lossless: what the guest hears is sample for sample what went into the host.
        guest.prepareToPlay(48000.0, 480);
        std::vector<float> sent, got;
        juce::Random noise(5);
        const auto stream = [&](int blocks, bool signal)
        {
            auto next = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b)
            {
                juce::AudioBuffer<float> out(2, 480), in(2, 480);
                for (int i = 0; i < 480; ++i)
                    for (int ch = 0; ch < 2; ++ch) out.setSample(ch, i, signal ? noise.nextFloat() * 2.4f - 1.2f : 0.0f);
                if (signal) sent.insert(sent.end(), out.getReadPointer(1), out.getReadPointer(1) + 480);
                host.processBlock(out, midi);
                in.clear();
                guest.processBlock(in, midi);
                got.insert(got.end(), in.getReadPointer(1), in.getReadPointer(1) + 480);
                std::this_thread::sleep_until(next += std::chrono::milliseconds(10));
            }
        };
        const auto lossless = [&]
        {
            const auto start = std::search(got.begin(), got.end(), sent.begin(), sent.begin() + 64);
            return (size_t) (got.end() - start) >= sent.size() && std::equal(sent.begin(), sent.end(), start);
        };
        host.startLive();
        CHECK(host.snapshot().live);
        CHECK(waitFor([&] { return host.snapshot().theyAccept; }, 10));
        stream(150, true);
        stream(100, false);
        CHECK(lossless()); // including peaks above full scale
        CHECK(!host.snapshot().liveDropping);
        host.stopLive();
        CHECK(waitFor([&] { return !host.snapshot().live; }, 5));
        CHECK(host.snapshot().takesWaiting == 0); // going live writes no file
    }

    // Audio-thread safety: the host calls reset() on transport start and must not drop the connection.
    host.reset();
    CHECK(host.snapshot().open);

    // Either side can leave and come back with no new exchange of codes.
    const auto offerCode = host.snapshot().code;
    const auto bothOpen = [&] { return host.snapshot().open && guest.snapshot().open; };
    guest.endSession();
    CHECK(waitFor([&] { return host.snapshot().theyLeft && !host.snapshot().open; }, 20));
    guest.startJoin(offerCode); // pasting the original code again
    CHECK(waitFor(bothOpen, 90));
    host.endSession();
    CHECK(waitFor([&] { return guest.snapshot().theyLeft && !guest.snapshot().open; }, 20));
    CHECK(host.snapshot().canReconnect);
    host.reconnect();
    CHECK(waitFor(bothOpen, 90));
    host.endSession();
    guest.endSession();

    // Short codes, through the code server named at build time or in DAW_SHARE_SERVER.
    if (Rendezvous::server().isNotEmpty())
    {
        ShareProcessor caller, friendSide, late;
        caller.pairingFile = folder.getChildFile("caller.json");
        friendSide.pairingFile = folder.getChildFile("friend.json");
        late.pairingFile = folder.getChildFile("late.json");
        caller.hostRoom();
        CHECK(waitFor([&] { return caller.snapshot().room.length() == 6; }, 20));
        if (const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_ROOM", {}); path.isNotEmpty())
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor(caller.createEditor());
            juce::MessageManager::getInstance()->runDispatchLoopUntil(500);
            juce::File file(path); file.deleteFile();
            juce::FileOutputStream out(file);
            CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
        }
        friendSide.joinRoom(caller.snapshot().room.toLowerCase());
        CHECK(waitFor([&] { return caller.snapshot().open && friendSide.snapshot().open; }, 30));
        late.joinRoom("ZZZZZZ");
        CHECK(waitFor([&] { return late.snapshot().error.isNotEmpty(); }, 10));
        caller.hostRoom(); // restarting while waiting must cancel cleanly
        caller.endSession();
    }

    // A garbage code surfaces an error without crashing.
    ShareProcessor third;
    third.pairingFile = folder.getChildFile("third.json");
    third.startJoin("not a code");
    CHECK(waitFor([&] { return third.snapshot().error.isNotEmpty(); }, 5));

    received.deleteFile();
    folder.deleteRecursively();
    std::cout << (failures == 0 ? "processor test passed\n" : "processor test FAILED\n");
    return failures;
}
