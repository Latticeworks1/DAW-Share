// Drives two ShareProcessor instances through the same calls the editor makes: host, join, reply, send, receive.
#include "PluginProcessor.h"
#include "Updates.h"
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

    // Stands in for the computer's output, which a test must not play through; the test asks for the blocks itself.
    struct CountedOutput : playback::Output
    {
        explicit CountedOutput(int& count) : open(count) { ++open; }
        ~CountedOutput() override { --open; }
        int& open;
    };
    int outputsOpen = 0;
    ShareProcessor host, guest;
    const auto counted = [&](juce::String&) -> std::unique_ptr<playback::Output> { return std::make_unique<CountedOutput>(outputsOpen); };
    host.openOutput = guest.openOutput = counted;
    host.hostAway = guest.hostAway = [] { return true; };
    host.pairingFile = folder.getChildFile("host.json"); // never the user's saved pairing
    guest.pairingFile = folder.getChildFile("guest.json");
    // Pictures of the smallest window: DAW_SHARE_SNAPSHOT_NETWORK=/path/to/name
    const auto smallest = [](ShareProcessor& side, const juce::String& path)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(side.createEditor());
        editor->setSize(560, 420);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(1300);
        juce::File file(path); file.deleteFile();
        juce::FileOutputStream out(file);
        CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
    };
    const auto networkPath = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_NETWORK", {});
    if (networkPath.isNotEmpty()) smallest(guest, networkPath + "-start.png");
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
        // From half a second in, once the delay has been measured.
        const auto lossless = [&]
        {
            const auto from = sent.begin() + 24000;
            const auto start = std::search(got.begin(), got.end(), from, from + 64);
            return got.end() - start >= sent.end() - from && std::equal(from, sent.end(), start);
        };
        // Either person can ask the other to pause, and learns whether the request can be seen. The timers run as in a DAW.
        using Request = ShareProcessor::SessionState::PauseRequest;
        const auto until = [](auto condition)
        {
            for (int i = 0; i < 100 && !condition(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
            return condition();
        };
        bool visible = false;
        for (auto* side : {&host, &guest}) side->windowShowing = [&] { return visible; };
        for (auto [asking, asked] : {std::pair(&host, &guest), std::pair(&guest, &host)})
        {
            visible = false;
            asking->askToPause();
            CHECK(until([&] { return asked->snapshot().pauseAsked && asking->snapshot().pauseRequest == Request::hidden; }));
            visible = true;
            CHECK(until([&] { return asking->snapshot().pauseRequest == Request::shown; }));
            if (const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_PAUSE", {}); path.isNotEmpty() && asking == &host)
            {
                for (auto* side : {asking, asked})
                {
                    std::unique_ptr<juce::AudioProcessorEditor> editor(side->createEditor());
                    juce::File file(path + (side == asking ? "-asking.png" : "-asked.png")); file.deleteFile();
                    juce::FileOutputStream image(file);
                    CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), image));
                    if (side == asked) smallest(*side, path + "-smallest.png");
                }
            }
            asked->agreeToPause();
            CHECK(until([&] { return asking->snapshot().pauseRequest == Request::none; }));
            CHECK(asking->snapshot().status.contains("OK") && !asked->snapshot().pauseAsked);
            asking->askToPause();
            CHECK(until([&] { return asked->snapshot().pauseAsked; }));
            asking->cancelPauseRequest();
            CHECK(until([&] { return !asked->snapshot().pauseAsked; }));
            asking->dismissMessage();
        }

        const auto previewsBefore = guest.incoming.stream.previewFramesPlayed(), arrivedBefore = guest.incoming.stream.previewFramesArrived();
        host.startLive();
        CHECK(host.snapshot().live);
        CHECK(waitFor([&] { return host.snapshot().theyAccept; }, 10));
        CHECK(!host.snapshot().theyHear); // accepted, but nothing has played yet
        // The readout is never caught between counting a block and counting that it went out uncompressed.
        std::atomic<bool> reading {true};
        int uneven = 0, readings = 0;
        std::thread reader([&]
        {
            for (; reading; ++readings, std::this_thread::sleep_for(std::chrono::microseconds(50)))
            {
                const auto n = host.snapshot().network;
                uneven += n.blocks != n.uncompressed;
            }
        });
        stream(150, true);
        reading = false;
        reader.join();
        std::cout << "readout uneven in " << uneven << " of " << readings << " readings\n";
        CHECK(readings > 100 && uneven == 0);
        CHECK(host.snapshot().theyHear && guest.snapshot().hearing);
        stream(100, false);
        CHECK(lossless()); // including peaks above full scale
        // The preview travelled with it, and on a connection that keeps up almost none of it was needed.
        CHECK(guest.incoming.stream.previewFramesArrived() - arrivedBefore > 48000);
        CHECK(guest.incoming.stream.previewFramesPlayed() - previewsBefore < 4800);
        CHECK(!host.snapshot().liveDropping);
        {
            const auto a = host.snapshot().network, b = guest.snapshot().network;
            CHECK(a.blocks > 0 && a.uncompressed == a.blocks);
            CHECK(a.sent > 2 * 48000 * 8 && b.received > 2 * 48000 * 8); // two and a half seconds uncompressed
            CHECK(b.heard > 48000 && b.dropouts == 0 && b.roundTripMs >= 0.0);
            CHECK(b.delayMs > 400.0 && b.delayMs < 700.0);
        }
        if (const auto path = networkPath; path.isNotEmpty())
        {
            for (auto* side : {&host, &guest})
            {
                side->showNetwork = true;
                std::unique_ptr<juce::AudioProcessorEditor> editor(side->createEditor());
                for (int i = 0; i < 26; ++i) { stream(10, true); juce::MessageManager::getInstance()->runDispatchLoopUntil(2); }
                juce::File file(path + (side == &host ? "-sender.png" : "-listener.png")); file.deleteFile();
                juce::FileOutputStream out(file);
                CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
            }
        }
        CHECK(host.snapshot().peerVersion == DAW_SHARE_VERSION && !host.snapshot().peerOlder && !host.snapshot().liveMismatch);

        if (networkPath.isNotEmpty()) smallest(guest, networkPath + "-smallest.png");

        // While the listener exports, their audio stays out of the file. The same call outside an export has it.
        const auto listenerPeak = [&](bool exporting)
        {
            guest.setNonRealtime(exporting);
            got.clear();
            stream(60, true);
            guest.setNonRealtime(false);
            float p = 0;
            for (auto v : got) p = std::max(p, std::abs(v));
            return p;
        };
        CHECK(listenerPeak(false) > 0.5f);
        CHECK(listenerPeak(true) == 0.0f);
        stream(30, true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
        CHECK(outputsOpen == 0);

        // The listener's DAW stops calling the plugin: its own output takes the audio over, still sample for sample.
        juce::AudioBuffer<float> out(2, 480), in(2, 480);
        const auto pass = [&](bool hostCalls, bool dawCalls, std::vector<float>& fromOwn, std::vector<float>& fromDaw)
        {
            for (int i = 0; i < 480; ++i)
                for (int ch = 0; ch < 2; ++ch) out.setSample(ch, i, noise.nextFloat() - 0.5f);
            if (hostCalls)
            {
                sent.insert(sent.end(), out.getReadPointer(1), out.getReadPointer(1) + 480);
                host.processBlock(out, midi);
            }
            if (dawCalls)
            {
                in.clear();
                guest.processBlock(in, midi);
                fromDaw.insert(fromDaw.end(), in.getReadPointer(1), in.getReadPointer(1) + 480);
            }
            in.clear();
            guest.incoming.fromOwnOutput(in, 48000.0);
            fromOwn.insert(fromOwn.end(), in.getReadPointer(1), in.getReadPointer(1) + 480);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(10); // lets the processor's timer run
        };
        const auto peak = [](const std::vector<float>& v) { float p = 0; for (auto x : v) p = std::max(p, std::abs(x)); return p; };
        const auto excerptIsExact = [&](const std::vector<float>& v)
        {
            if (v.size() < 9600 || peak(v) == 0.0f) return false;
            const auto end = v.end() - 960; // two blocks from the end, clear of any handover
            return std::search(sent.begin(), sent.end(), end - 4800, end) != sent.end();
        };
        sent.clear();
        std::vector<float> own, daw;
        for (int i = 0; i < 150; ++i) pass(true, false, own, daw);
        CHECK(outputsOpen == 1);
        CHECK(guest.snapshot().ownOutput);
        CHECK(excerptIsExact(own));

        // The DAW comes back: the audio returns to it and the own output is closed.
        own.clear();
        for (int i = 0; i < 100; ++i) pass(true, true, own, daw);
        CHECK(peak(own) == 0.0f);
        CHECK(excerptIsExact(daw));
        CHECK(outputsOpen == 0);

        // Bypassed is not stopped: nothing is moved to the own output.
        own.clear();
        for (int i = 0; i < 60; ++i)
        {
            guest.processBlockBypassed(in, midi);
            pass(true, false, own, daw);
        }
        CHECK(peak(own) == 0.0f);
        CHECK(outputsOpen == 0);

        // The sender's DAW stops: the sender is told.
        CHECK(!host.snapshot().hostStalled);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        CHECK(host.snapshot().hostStalled);

        // Nothing arrives any more, so no output is held open.
        std::this_thread::sleep_for(std::chrono::milliseconds(2200));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
        CHECK(outputsOpen == 0);

        // Set DAW_SHARE_TEST_DEVICE to check that the real default output opens and asks for audio. It plays silence.
        if (juce::SystemStats::getEnvironmentVariable("DAW_SHARE_TEST_DEVICE", {}).isNotEmpty())
        {
            playback::Incoming silent;
            playback::DeviceOutput device(silent);
            const auto error = device.open();
            if (error.isNotEmpty()) std::cerr << error << "\n";
            CHECK(error.isEmpty());
            juce::MessageManager::getInstance()->runDispatchLoopUntil(1000);
            // Started on another device, it moves to the default one. Only the test's own output changes.
            auto& devices = device.devices();
            const auto usual = devices.getAudioDeviceSetup().outputDeviceName;
            for (const auto& name : devices.getCurrentDeviceTypeObject()->getDeviceNames(false))
            {
                if (name == usual) continue;
                auto setup = devices.getAudioDeviceSetup();
                setup.outputDeviceName = name;
                if (devices.setAudioDeviceSetup(setup, false).isNotEmpty()) continue;
                CHECK(devices.getAudioDeviceSetup().outputDeviceName == name);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(2500);
                CHECK(devices.getAudioDeviceSetup().outputDeviceName == usual);
                const auto blocks = silent.blocksAskedByOwnOutput();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(500);
                CHECK(silent.blocksAskedByOwnOutput() > blocks);
                std::cout << "moved from " << name << " back to " << usual << "\n";
                break;
            }
            std::cout << "default output asked for " << silent.blocksAskedByOwnOutput() << " blocks in one second\n";
            CHECK(silent.blocksAskedByOwnOutput() > 10);
        }
        // The sender's DAW moves to another sample rate in the middle of the stream, as when its device changes.
        host.prepareToPlay(44100.0, 441);
        std::vector<float> after;
        // Playback begins within the longest delay, about 102 blocks, however slowly this computer runs the loop. The
        // second after that is measured, since the resampler's start-up ripple around silence also crosses zero.
        for (int b = 0; b < 220; ++b)
        {
            juce::AudioBuffer<float> tone(2, 441), heardBlock(2, 480);
            for (int i = 0; i < 441; ++i, phase += juce::MathConstants<double>::twoPi * 440.0 / 44100.0)
                for (int ch = 0; ch < 2; ++ch) tone.setSample(ch, i, 0.5f * (float) std::sin(phase));
            host.processBlock(tone, midi);
            heardBlock.clear();
            guest.processBlock(heardBlock, midi);
            if (b >= 120) after.insert(after.end(), heardBlock.getReadPointer(0), heardBlock.getReadPointer(0) + 480);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        int rising = 0;
        for (size_t i = 1; i < after.size(); ++i) rising += after[i - 1] < 0.0f && after[i] >= 0.0f;
        std::cout << "after the sender moved to 44.1 kHz: " << rising << " Hz\n";
        CHECK(std::abs(rising - 440) < 25);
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
        caller.setMyName("Maya");
        friendSide.setMyName(" Sam Rivers\n");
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
        // They know each other now, so the next session needs no code. Requests are seen only while a window is open.
        const auto until = [](auto condition, int seconds)
        {
            for (int i = 0; i < seconds * 50 && !condition(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
            return condition();
        };
        const auto picture = [](ShareProcessor& side, const char* name, int width = 640, int height = 500)
        {
            const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_PEOPLE", {});
            if (path.isEmpty()) return;
            std::unique_ptr<juce::AudioProcessorEditor> editor(side.createEditor());
            editor->setSize(width, height);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            juce::File file(path + "-" + name + ".png"); file.deleteFile();
            juce::FileOutputStream out(file);
            CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
        };
        bool callerOpen = false, friendOpen = false;
        caller.windowShowing = [&] { return callerOpen; };
        friendSide.windowShowing = [&] { return friendOpen; };
        CHECK(until([&] { return caller.snapshot().people.size() == 1 && friendSide.snapshot().people.size() == 1; }, 5));
        CHECK(caller.snapshot().people[0].name == "Sam Rivers" && friendSide.snapshot().people[0].name == "Maya");
        caller.endSession();
        friendSide.endSession();
        callerOpen = friendOpen = true;
        CHECK(until([&] { return caller.snapshot().people[0].here && friendSide.snapshot().people[0].here; }, 12));
        picture(caller, "start");
        picture(caller, "smallest", 560, 420);
        caller.showNetwork = true; picture(caller, "smallest-network", 560, 420); caller.showNetwork = false;
        const auto friendId = caller.snapshot().people[0].id, callerId = friendSide.snapshot().people[0].id;

        caller.askToConnect(friendId); // declined
        CHECK(until([&] { return friendSide.snapshot().rung && caller.snapshot().askingHere; }, 12));
        CHECK(friendSide.snapshot().ringFrom == "Maya");
        picture(caller, "asking");
        picture(friendSide, "asked");
        friendSide.answerRing(false);
        CHECK(until([&] { return caller.snapshot().error == "Sam Rivers cannot right now." && caller.snapshot().phase == ShareProcessor::Phase::idle; }, 12));
        CHECK(!friendSide.snapshot().rung);

        friendSide.askToConnect(callerId); // withdrawn, from the other side
        CHECK(until([&] { return caller.snapshot().rung; }, 12));
        friendSide.endSession();
        CHECK(until([&] { return !caller.snapshot().rung; }, 12));

        friendOpen = false; // asked with the window closed, then opened and accepted
        juce::MessageManager::getInstance()->runDispatchLoopUntil(13000);
        caller.askToConnect(friendId);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(3000);
        CHECK(!caller.snapshot().askingHere && !friendSide.snapshot().rung && caller.snapshot().asking == "Sam Rivers");
        friendOpen = true;
        CHECK(until([&] { return friendSide.snapshot().rung; }, 12));
        friendSide.answerRing(true);
        CHECK(until([&] { return caller.snapshot().open && friendSide.snapshot().open; }, 30));
        CHECK(until([&] { return !friendSide.snapshot().rung && caller.snapshot().people.size() == 1; }, 5));

        late.windowShowing = [] { return false; };
        late.joinRoom("ZZZZZZ");
        CHECK(waitFor([&] { return late.snapshot().error.isNotEmpty(); }, 10));
        caller.hostRoom(); // restarting while waiting must cancel cleanly
        caller.endSession();
    }

    // A release is offered only if it is newer and has this computer's installer.
    {
        const juce::String url = "https://github.com/Latticeworks1/DAW-Share/releases/download/v0.10.0/setup.exe";
        const juce::String json = "{\"tag_name\":\"v0.10.0\",\"assets\":[{\"name\":\"setup.exe\",\"browser_download_url\":\"" + url + "\"}]}";
        CHECK(Updates::parse(json, "0.9.9", "setup.exe").version == "0.10.0");
        CHECK(Updates::parse(json, "0.9.9", "setup.exe").installer == url);
        CHECK(Updates::parse(json, "0.10.0", "setup.exe").version.isEmpty());
        CHECK(Updates::parse(json, "0.11.0", "setup.exe").version.isEmpty());
        CHECK(Updates::parse(json, "0.9.9", "other.pkg").version.isEmpty());
        CHECK(Updates::parse(json.replace("github.com/Latticeworks1", "example.com"), "0.9.9", "setup.exe").version.isEmpty());
        CHECK(Updates::parse("not json", "0.9.9", "setup.exe").version.isEmpty());
       #if JUCE_MAC
        // A copy replaced on disk is reported until the restart, also after an older reading of the same place.
        const auto place = folder.getChildFile("DAW Share.vst3");
        const auto put = [&](const juce::String& version)
        {
            place.getChildFile("Contents").createDirectory();
            place.getChildFile("Contents/Info.plist").replaceWithText("<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleName</key><string>DAW Share</string>"
                "<key>CFBundleShortVersionString</key><string>" + version + "</string></dict></plist>");
        };
        CHECK(Updates::waiting({place}, "0.5.7").isEmpty()); // not there
        put("0.5.7");
        CHECK(Updates::versionOf(place) == "0.5.7" && Updates::waiting({place}, "0.5.7").isEmpty());
        put("0.5.10");
        CHECK(Updates::waiting({folder.getChildFile("none.vst3"), place}, "0.5.7") == "0.5.10");
        CHECK(Updates::waiting({place}, "0.6.0").isEmpty());
        const auto real = juce::File("~/Library/Audio/Plug-Ins/VST3/DAW Share.vst3"); // where there is one, it can be read
        CHECK(!real.exists() || Updates::isNewer(Updates::versionOf(real), "0.0.1"));
       #endif
        CHECK(!Updates::isNewer("nonsense", "0.0.1") && !Updates::isNewer({}, "0.0.1"));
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
