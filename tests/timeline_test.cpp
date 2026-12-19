// The listener's timeline with no network in between: preview and uncompressed packets are delivered on a simulated
// clock, the uncompressed ones late or not at all for part of the stream.
#include "Live.h"

#include <algorithm>
#include <cmath>
#include <iostream>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::cerr << "FAIL line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

struct Result { double exact = 0, audible = 0, error = 0; uint64_t preview = 0, missing = 0; };

// lateness(second) is how long an uncompressed block sent at that time takes, in seconds; negative means never sent.
template <typename Lateness>
static Result run(double rate, Lateness lateness, bool withPreview)
{
    live::Player takes;
    live::Timeline timeline;
    live::PreviewDecoder decoder(takes, timeline);
    live::PreviewEncoder encoder;
    const int block = (int) (rate / 100);
    const uint64_t first = 1u << 20;
    const auto signal = [rate](uint64_t n) { return (float) (0.5 * std::sin(juce::MathConstants<double>::twoPi * 440.0 * (double) n / rate)); };
    std::vector<std::pair<double, std::vector<std::byte>>> flying;
    std::vector<float> heard;
    for (int tick = 0; tick < 800; ++tick) // 8 s in 10 ms steps; the sender stops after 7 s
    {
        const double time = tick * 0.01;
        if (tick < 700)
        {
            std::vector<float> frames((size_t) block * 2);
            const uint64_t at = first + (uint64_t) tick * (uint64_t) block;
            for (int i = 0; i < block; ++i) frames[(size_t) i * 2] = frames[(size_t) i * 2 + 1] = signal(at + (uint64_t) i);
            if (withPreview)
                encoder.push(frames.data(), block, rate, at, (uint32_t) rate,
                             [&](const std::byte* data, size_t size) { decoder.push(data, size); });
            if (const double late = lateness(time); late >= 0.0)
            {
                std::vector<std::byte> packet(live::liveHeaderBytes + frames.size() * sizeof(float));
                const auto wire = (uint32_t) rate;
                std::memcpy(packet.data(), &wire, 4);
                std::memcpy(packet.data() + 4, &at, 8);
                std::memcpy(packet.data() + live::liveHeaderBytes, frames.data(), frames.size() * sizeof(float));
                flying.push_back({time + late, std::move(packet)});
            }
        }
        // Reliable and ordered: a late packet holds back those behind it.
        while (!flying.empty() && flying.front().first <= time)
        {
            timeline.push(flying.front().second.data(), flying.front().second.size());
            flying.erase(flying.begin());
        }
        juce::AudioBuffer<float> out(2, block);
        out.clear();
        timeline.mix(out, rate);
        heard.insert(heard.end(), out.getReadPointer(0), out.getReadPointer(0) + block);
    }

    // Line the output up with the input by its first uncompressed run: the preview starts a little before the input
    // does, with the codec's near-silent lead-in.
    Result result;
    std::vector<float> opening(200);
    for (size_t i = 0; i < opening.size(); ++i) opening[i] = signal(first + (uint64_t) block + i);
    const auto found = std::search(heard.begin(), heard.end(), opening.begin(), opening.end());
    CHECK(found != heard.end() && found - heard.begin() >= block);
    if (found == heard.end() || found - heard.begin() < block) return result;
    const auto start = (size_t) (found - heard.begin()) - (size_t) block;
    const size_t length = (size_t) (rate * 6.0);
    size_t exact = 0, audible = 0;
    double worst = 0.0;
    for (size_t i = 0; i < length && start + i < heard.size(); ++i)
    {
        const float wanted = signal(first + i), got = heard[start + i];
        exact += got == wanted;
        worst = std::max(worst, (double) std::abs(got - wanted));
    }
    for (size_t window = 0; window + (size_t) block <= length && start + window + (size_t) block <= heard.size(); window += (size_t) block)
    {
        float peak = 0;
        for (int i = 0; i < block; ++i) peak = std::max(peak, std::abs(heard[start + window + (size_t) i]));
        audible += peak > 0.25f;
    }
    result.exact = 100.0 * (double) exact / (double) length;
    result.audible = 100.0 * (double) audible / (double) (length / (size_t) block);
    result.error = worst;
    result.preview = timeline.previewFramesPlayed();
    result.missing = timeline.missingFramesPlayed();
    return result;
}

int main()
{
    const auto report = [](const char* name, const Result& r)
    {
        std::cout << name << ": exact " << r.exact << " %, audible " << r.audible << " %, worst error " << r.error
                  << ", preview frames " << r.preview << ", missing " << r.missing << "\n";
    };
    for (const double rate : {48000.0, 44100.0, 96000.0})
    {
        std::cout << rate << " Hz\n";
        const auto good = run(rate, [](double) { return 0.03; }, true);
        report("  steady", good);
        CHECK(good.exact > 99.9);

        const auto cut = run(rate, [](double t) { return t >= 2.0 && t < 4.0 ? -1.0 : 0.03; }, true);
        report("  uncompressed cut for 2 s", cut);
        CHECK(cut.audible > 99.0);
        CHECK(cut.exact > 60.0 && cut.exact < 75.0);
        CHECK(cut.error < 0.1); // the preview is in step with the frames it stands in for
        CHECK(cut.preview > (uint64_t) (rate * 1.8));

        const auto slow = run(rate, [](double t) { return t >= 2.0 && t < 4.0 ? 1.5 : 0.03; }, true);
        report("  uncompressed 1.5 s late", slow);
        CHECK(slow.audible > 99.0);
        CHECK(slow.error < 0.1);

        const auto alone = run(rate, [](double t) { return t >= 2.0 && t < 4.0 ? -1.0 : 0.03; }, false);
        report("  same cut without preview", alone); // the control: the cut is audible when nothing covers it
        CHECK(alone.audible < 75.0);
    }
    std::cout << (failures == 0 ? "timeline test passed\n" : "timeline test FAILED\n");
    return failures;
}
