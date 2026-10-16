// Drives two ShareProcessor instances through the same calls the editor makes: host, join, reply, send, receive.
#include "PluginProcessor.h"
#include <juce_cryptography/juce_cryptography.h>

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
    host.startHost();
    CHECK(waitFor([&] { return host.snapshot().code.isNotEmpty(); }, 20));
    guest.startJoin(host.snapshot().code);
    CHECK(waitFor([&] { return guest.snapshot().code.isNotEmpty(); }, 20));
    host.applyReply(guest.snapshot().code);
    CHECK(waitFor([&] { return host.snapshot().open && guest.snapshot().open; }, 30));

    host.sendFile(source);
    CHECK(waitFor([&] { return guest.snapshot().receivedPath.isNotEmpty(); }, 60));
    const juce::File received(guest.snapshot().receivedPath);
    CHECK(received.existsAsFile());
    CHECK(received.getSize() == source.getSize());
    CHECK(received.getParentDirectory() == ShareProcessor::receiveFolder());
    CHECK(juce::SHA256(received).toHexString() == juce::SHA256(source).toHexString());
    CHECK(host.snapshot().error.isEmpty() && guest.snapshot().error.isEmpty());

    // Audio-thread safety: the host calls reset() on transport start and must not drop the connection.
    host.reset();
    CHECK(host.snapshot().open);

    // A garbage code surfaces an error without crashing.
    ShareProcessor third;
    third.startJoin("not a code");
    CHECK(waitFor([&] { return third.snapshot().error.isNotEmpty(); }, 5));

    received.deleteFile();
    folder.deleteRecursively();
    std::cout << (failures == 0 ? "processor test passed\n" : "processor test FAILED\n");
    return failures;
}
