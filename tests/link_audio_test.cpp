// Saving audio from links, without the internet: a WebM file made here, damaged copies of it, and on macOS and Linux a
// script in the place of yt-dlp. With DAW_SHARE_YTDLP=/path/to/yt-dlp and DAW_SHARE_LINK=address the real program is run.
#include "LinkAudio.h"

#include <opus.h>

#include <iostream>

namespace
{
int failures = 0;
#define CHECK(x) do { if (! (x)) { ++failures; std::cout << "FAIL line " << __LINE__ << ": " #x "\n"; } } while (false)

using Bytes = std::vector<uint8_t>;
void add(Bytes& to, const Bytes& more) { to.insert(to.end(), more.begin(), more.end()); }

Bytes element(const Bytes& id, const Bytes& body, bool open = false)
{
    Bytes out = id;
    if (open) out.push_back(0xff);
    else for (int i = 3; i >= 0; --i) out.push_back((uint8_t) ((body.size() >> (8 * i)) | (i == 3 ? 0x10 : 0)));
    add(out, body);
    return out;
}

constexpr int rate = 48000, frame = 960, seconds = 3;

Bytes webm(int channels, bool open)
{
    int error = 0, runIn = 0;
    auto* encoder = opus_encoder_create(rate, channels, OPUS_APPLICATION_AUDIO, &error);
    opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&runIn));
    Bytes head {'O','p','u','s','H','e','a','d', 1, (uint8_t) channels, (uint8_t) runIn, (uint8_t) (runIn >> 8), 0x80, 0xbb, 0, 0, 0, 0, 0};
    Bytes clusters;
    std::vector<float> sound((size_t) (frame * channels));
    for (int n = 0; n < seconds * rate / frame; n += 50)
    {
        Bytes cluster = element({0xe7}, {0});
        for (int k = n; k < n + 50; ++k)
        {
            for (int i = 0; i < frame; ++i)
                for (int c = 0; c < channels; ++c) sound[(size_t) (i * channels + c)] = 0.5f * (float) std::sin(juce::MathConstants<double>::twoPi * 440.0 * (k * frame + i) / rate);
            Bytes block {0x81, 0, (uint8_t) (k - n), 0x80};
            Bytes packet(4000);
            packet.resize((size_t) opus_encode_float(encoder, sound.data(), frame, packet.data(), (int) packet.size()));
            add(block, packet);
            // Both ways in which a packet can be stored.
            if (k % 2) add(cluster, element({0xa3}, block)); else { block[3] = 0; add(cluster, element({0xa0}, element({0xa1}, block))); }
        }
        add(clusters, element({0x1f, 0x43, 0xb6, 0x75}, cluster, open));
    }
    opus_encoder_destroy(encoder);
    Bytes track = element({0xd7}, {1});
    add(track, element({0x86}, {'A','_','O','P','U','S'}));
    add(track, element({0x63, 0xa2}, head));
    Bytes segment = element({0x16, 0x54, 0xae, 0x6b}, element({0xae}, track));
    add(segment, clusters);
    Bytes file = element({0x1a, 0x45, 0xdf, 0xa3}, element({0x42, 0x82}, {'w','e','b','m'}));
    add(file, element({0x18, 0x53, 0x80, 0x67}, segment, open));
    return file;
}

std::unique_ptr<juce::AudioFormatReader> open(const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(file));
}

// How well the sound matches a 440 Hz tone, from 0 to 1, with its level.
std::pair<double, double> tone(const juce::File& file)
{
    const auto reader = open(file);
    if (reader == nullptr) return {};
    const int from = (int) reader->sampleRate / 2, count = (int) reader->sampleRate;
    juce::AudioBuffer<float> sound((int) reader->numChannels, count);
    reader->read(&sound, 0, count, from, true, true);
    double s = 0, c = 0, power = 0;
    for (int i = 0; i < count; ++i)
    {
        const double v = sound.getSample(0, i), angle = juce::MathConstants<double>::twoPi * 440.0 * i / reader->sampleRate;
        s += v * std::sin(angle); c += v * std::cos(angle); power += v * v;
    }
    return {std::sqrt((s * s + c * c) * 2.0 / (count * power + 1e-12)), std::sqrt(power / count * 2.0)};
}

bool waitFor(const std::function<bool()>& ready, double limit)
{
    const auto until = juce::Time::getMillisecondCounterHiRes() + limit * 1000.0;
    while (! ready()) { if (juce::Time::getMillisecondCounterHiRes() > until) return false; juce::Thread::sleep(10); }
    return true;
}
}

int main()
{
    using Stage = LinkAudio::Stage;
    const auto place = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("daw-share-link-test-" + juce::Uuid().toString());
    place.createDirectory();
    const juce::ScopeGuard cleanUp {[&] { place.deleteRecursively(); }};
    std::atomic<bool> stop {false};
    juce::String problem;

    for (const auto* yes : {"https://youtu.be/jNQXAC9IVRw", "https://soundcloud.com/a/b", "https://someone.bandcamp.com/track/x", "https://example.com/loop.WAV?x=1"}) CHECK(LinkAudio::suits(yes));
    for (const auto* no : {"https://example.com/beat", "https://notyoutube.com/watch?v=1", "https://youtube.com", "https://example.com/a?b=c.wav"}) CHECK(! LinkAudio::suits(no));

    for (const int channels : {1, 2})
        for (const bool open : {false, true})
        {
            const auto data = webm(channels, open);
            const auto from = place.getChildFile("a.webm"), to = place.getChildFile("a.wav");
            from.replaceWithData(data.data(), data.size());
            to.deleteFile();
            CHECK(LinkAudio::toWav(from, to, stop, problem) == to && problem.isEmpty());
            const auto reader = ::open(to);
            CHECK(reader != nullptr && (int) reader->numChannels == channels && reader->bitsPerSample == 24 && std::abs(reader->lengthInSamples - seconds * rate) < 1000);
            const auto [match, level] = tone(to);
            CHECK(match > 0.99 && std::abs(level - 0.5) < 0.02);
        }

    // Damaged files end early or are refused; none may crash or run on.
    {
        const auto good = webm(2, false);
        juce::Random random(7);
        const auto from = place.getChildFile("bad.webm"), to = place.getChildFile("bad.wav");
        for (int n = 0; n < 400; ++n)
        {
            auto bad = good;
            for (int k = random.nextInt(12) + 1; --k >= 0;) bad[(size_t) random.nextInt(n % 2 ? 200 : (int) bad.size())] = (uint8_t) random.nextInt(256);
            if (n % 3 == 0) bad.resize((size_t) random.nextInt((int) bad.size()));
            from.replaceWithData(bad.data(), bad.size());
            to.deleteFile();
            juce::String said;
            LinkAudio::toWav(from, to, stop, said);
            CHECK(to.getSize() < 64 * 1024 * 1024);
        }
    }

   #if ! JUCE_WINDOWS
    {
        const auto data = webm(2, false);
        place.getChildFile("source.webm").replaceWithData(data.data(), data.size());
        const auto script = place.getChildFile("yt-dlp");
        script.replaceWithText("#!/bin/sh\nfor last; do :; done\nwhile [ $# -gt 0 ]; do [ \"$1\" = -P ] && out=\"$2\"; shift; done\n"
            "case \"$last\" in\n"
            "*gone*) echo 'ERROR: [youtube] x: Video unavailable'; exit 1;;\n"
            "*live*) echo '[download] x does not pass filter (!is_live), skipping ..'; exit 0;;\n"
            "*hang*) (sleep 30; echo late) & echo 'DAWSHARE|5|10|NA'; wait;;\n"
            "esac\n"
            "echo 'DAWTITLE|\"Kick \\/ Snare: \\u00e9\\\"\"'\necho 'DAWSHARE|5|10|NA'\nsleep 0.3\ncp '" + place.getChildFile("source.webm").getFullPathName() + "' \"$out/audio.webm\"\n", false, false, "\n");
        script.setExecutePermission(true);
        juce::Array<juce::File> saved;
        std::mutex guard;
        LinkAudio audio;
        audio.tool = script;
        audio.folder = place.getChildFile("music");
        audio.onSaved = [&](const juce::File& file) { std::lock_guard<std::mutex> inner(guard); saved.add(file); };
        const juce::String one = "https://a.com/one", two = "https://a.com/two", hang = "https://a.com/hang";
        audio.save(one, "");
        audio.save(two, "");
        CHECK(waitFor([&] { return audio.look(one).part > 0.4f; }, 5));
        CHECK(audio.look(two).stage == Stage::waiting);
        CHECK(waitFor([&] { return audio.look(one).stage == Stage::saved && audio.look(two).stage == Stage::saved; }, 10));
        { std::lock_guard<std::mutex> inner(guard); CHECK(saved.size() == 2 && saved[0] != saved[1] && tone(saved[0]).first > 0.99); }
        CHECK(audio.look(one).file.getFileName() == juce::String::fromUTF8("Kick  Snare \xc3\xa9.wav"));
        std::cout << "named: " << audio.look(one).file.getFileName() << "\n";
        audio.save("https://a.com/gone", "");
        audio.save("https://a.com/live", "");
        CHECK(waitFor([&] { return audio.look("https://a.com/live").stage == Stage::failed; }, 10));
        CHECK(audio.look("https://a.com/gone").problem == "It is no longer there." && audio.look("https://a.com/live").problem.contains("two hours"));
        // Cancelling stops it and what it started, and the same link can be saved again at once.
        audio.save(hang, "");
        CHECK(waitFor([&] { return audio.look(hang).part > 0.4f; }, 5));
        const auto before = juce::Time::getMillisecondCounterHiRes();
        audio.cancel(hang);
        CHECK(audio.look(hang).stage == Stage::none);
        audio.save(one, "");
        CHECK(waitFor([&] { return audio.look(one).stage == Stage::saved; }, 5));
        CHECK(juce::Time::getMillisecondCounterHiRes() - before < 3000.0);
        // Closing the plugin during a download does not wait for it.
        const auto closing = juce::Time::getMillisecondCounterHiRes();
        {
            LinkAudio brief;
            brief.tool = script; brief.folder = audio.folder;
            brief.save(hang, "");
            CHECK(waitFor([&] { return brief.look(hang).part > 0.4f; }, 5));
        }
        CHECK(juce::Time::getMillisecondCounterHiRes() - closing < 2500.0);
        audio.tool = place.getChildFile("missing");
        audio.save(two, "");
        CHECK(waitFor([&] { return audio.look(two).stage == Stage::failed; }, 5) && audio.look(two).problem.contains("could not be started"));
    }
   #endif

    const auto real = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_YTDLP", {}), link = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_LINK", {});
    if (real.isNotEmpty())
        for (const auto& address : juce::StringArray::fromTokens(link, " ", {}))
        {
            LinkAudio audio;
            audio.tool = juce::File(real);
            audio.folder = place.getChildFile("real");
            audio.save(address, "from the card");
            waitFor([&] { return ! audio.look(address).busy(); }, 60);
            const auto job = audio.look(address);
            std::cout << address << ": stage " << (int) job.stage << " " << job.problem << " " << job.file.getFileName() << ", tone " << tone(job.file).first << "\n";
        }
    std::cout << (failures == 0 ? "link audio test passed\n" : "link audio test FAILED\n");
    return failures == 0 ? 0 : 1;
}
