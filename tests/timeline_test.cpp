// The listener's timeline with no network in between: preview and uncompressed packets are delivered on a simulated
// clock, unevenly, late or not at all for part of the stream.
#include "Live.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <string>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::cerr << "FAIL line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

struct Scenario
{
    // How long a packet sent at that time takes, in seconds; negative means it is lost.
    std::function<double(double)> exact, preview;
    double drift = 0.0; // how much faster the sender's clock runs
    double seconds = 20.0;
    int block = 0;      // listener's block, 10 ms if 0
};

struct Result { double exact = 0, audible = 0, error = 0, delay = 0, firstDelay = 0, cpu = 0; uint64_t preview = 0, missing = 0, moves = 0; };

static Result run(double rate, const Scenario& scenario)
{
    live::Timeline timeline;
    live::PreviewDecoder decoder(timeline);
    live::PreviewEncoder encoder;
    const int chunk = (int) (rate / 100), block = scenario.block > 0 ? scenario.block : chunk;
    const uint64_t first = 1u << 20;
    // Two tones that never repeat together, so that a wrong position cannot look right.
    const auto signal = [rate](uint64_t n)
    {
        const double t = juce::MathConstants<double>::twoPi * (double) (n - (1u << 20)) / rate;
        return (float) (0.3 * std::sin(440.0 * t) + 0.2 * std::sin(311.127 * t));
    };
    struct Packet { double due; bool exact; std::vector<std::byte> bytes; };
    std::vector<Packet> flying;
    double lastExact = 0.0, nextSend = 0.0, delaySum = 0.0, cpu = 0.0;
    uint64_t sent = first;
    int64_t compared = 0, same = 0, blocks = 0, audible = 0, delays = 0;
    Result result;
    const double tick = block / rate;
    for (double time = 0.0; time < scenario.seconds; time += tick)
    {
        for (; nextSend <= time; nextSend += 0.01 / (1.0 + scenario.drift))
        {
            std::vector<float> frames((size_t) chunk * 2);
            const auto at = sent;
            sent += (uint64_t) chunk;
            for (int i = 0; i < chunk; ++i) frames[(size_t) i * 2] = frames[(size_t) i * 2 + 1] = signal(at + (uint64_t) i);
            encoder.push(frames.data(), chunk, rate, at, [&](const std::byte* data, size_t size)
            {
                if (const double late = scenario.preview(nextSend); late >= 0.0) flying.push_back({nextSend + late, false, {data, data + size}});
            });
            if (const double late = scenario.exact(nextSend); late >= 0.0)
            {
                std::vector<std::byte> packet(live::liveHeaderBytes + frames.size() * sizeof(float));
                const auto wire = (uint32_t) rate;
                std::memcpy(packet.data(), &wire, 4);
                std::memcpy(packet.data() + 4, &at, 8);
                std::memcpy(packet.data() + live::liveHeaderBytes, frames.data(), frames.size() * sizeof(float));
                lastExact = std::max(lastExact, nextSend + late); // reliable and ordered: a late packet holds back those behind it
                flying.push_back({lastExact, true, std::move(packet)});
            }
        }
        std::stable_sort(flying.begin(), flying.end(), [](const Packet& a, const Packet& b) { return a.due < b.due; });
        const auto begin = std::chrono::steady_clock::now();
        while (!flying.empty() && flying.front().due <= time)
        {
            const auto& p = flying.front();
            if (p.exact) timeline.push(p.bytes.data(), p.bytes.size(), p.due); else decoder.push(p.bytes.data(), p.bytes.size(), p.due);
            flying.erase(flying.begin());
        }
        juce::AudioBuffer<float> out(2, block);
        out.clear();
        timeline.mix(out, rate);
        cpu += std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        if (time < 1.0) continue;
        const auto from = timeline.nextFrame() - (uint64_t) block;
        float peak = 0.0f;
        for (int i = 0; i < block; ++i)
        {
            const float got = out.getSample(0, i), wanted = signal(from + (uint64_t) i);
            peak = std::max(peak, std::abs(got));
            ++compared;
            same += got == wanted;
            result.error = std::max(result.error, (double) std::abs(got - wanted));
        }
        ++blocks;
        audible += peak > 0.05f;
        const double delay = ((double) sent - (double) timeline.nextFrame()) / rate;
        if (time < 2.0) result.firstDelay = delay;
        if (time > scenario.seconds - 5.0) { delaySum += delay; ++delays; }
    }
    result.exact = 100.0 * (double) same / (double) compared;
    result.audible = 100.0 * (double) audible / (double) blocks;
    result.delay = delaySum / (double) delays;
    result.cpu = 100.0 * cpu / scenario.seconds;
    result.preview = timeline.previewFramesPlayed();
    result.missing = timeline.missingFramesPlayed();
    result.moves = timeline.corrections();
    return result;
}

// Sender and listener at their own sample rates, which may change while the sound goes on. Preview packets are slower
// than uncompressed ones, so after a change some of the old stream arrives late.
struct Tone { double pitch = 0, noise = 0, longestGap = 0; bool finite = true; };

static Tone across(std::function<double(double)> senderRate, std::function<double(double)> listenerRate, bool damaged = false)
{
    live::Timeline timeline;
    live::PreviewDecoder decoder(timeline);
    live::PreviewEncoder encoder;
    struct Packet { double due; bool exact; std::vector<std::byte> bytes; };
    std::vector<Packet> flying;
    uint64_t at = 1u << 20;
    double sending = 0.0, phase = 0.0, gap = 0.0;
    Tone tone;
    std::vector<float> last; // the final two seconds
    double time = 0.0;
    for (int step = 0; time < 8.0; ++step, time += 0.01)
    {
        const double rate = senderRate(time);
        const int count = (int) (rate / 100);
        if (sending != 0.0 && rate != sending) at += (uint64_t) (rate * 6.0);
        sending = rate;
        std::vector<float> frames((size_t) count * 2);
        for (int i = 0; i < count; ++i, phase += juce::MathConstants<double>::twoPi * 440.0 / rate)
            frames[(size_t) i * 2] = frames[(size_t) i * 2 + 1] = 0.5f * (float) std::sin(phase);
        if (damaged && step == 300) for (auto& v : frames) v = std::numeric_limits<float>::quiet_NaN();
        if (damaged && step == 320) for (auto& v : frames) v = 1.0e30f;
        std::vector<std::byte> packet(live::liveHeaderBytes + frames.size() * sizeof(float));
        const auto wire = (uint32_t) rate;
        std::memcpy(packet.data(), &wire, 4);
        std::memcpy(packet.data() + 4, &at, 8);
        std::memcpy(packet.data() + live::liveHeaderBytes, frames.data(), frames.size() * sizeof(float));
        flying.push_back({time + 0.03, true, std::move(packet)});
        encoder.push(frames.data(), count, rate, at, [&](const std::byte* data, size_t size) { flying.push_back({time + 0.09, false, {data, data + size}}); });
        at += (uint64_t) count;
        std::stable_sort(flying.begin(), flying.end(), [](const Packet& a, const Packet& b) { return a.due < b.due; });
        while (!flying.empty() && flying.front().due <= time)
        {
            const auto& p = flying.front();
            if (p.exact) timeline.push(p.bytes.data(), p.bytes.size(), p.due); else decoder.push(p.bytes.data(), p.bytes.size(), p.due);
            flying.erase(flying.begin());
        }
        const double out = listenerRate(time);
        juce::AudioBuffer<float> buffer(2, (int) (out / 100));
        buffer.clear();
        timeline.mix(buffer, out);
        float peak = 0.0f;
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float v = buffer.getSample(0, i);
            tone.finite = tone.finite && std::isfinite(v) && std::abs(v) <= live::liveLoudest * 1.5f;
            peak = std::max(peak, std::abs(v));
            if (time >= 6.0) last.push_back(v);
        }
        gap = peak > 0.25f ? 0.0 : gap + 0.01;
        if (time > 1.0) tone.longestGap = std::max(tone.longestGap, gap);
    }
    const double out = listenerRate(7.9);
    int crossings = 0;
    for (size_t i = 1; i < last.size(); ++i) crossings += last[i - 1] < 0.0f && last[i] >= 0.0f;
    tone.pitch = crossings * out / (double) last.size();
    // What is left of the last half second after its 440 Hz component is taken out.
    const size_t length = (size_t) (out / 2), start = last.size() - length;
    double s = 0, c = 0, total = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const double w = juce::MathConstants<double>::twoPi * 440.0 * (double) i / out;
        s += last[start + i] * std::sin(w); c += last[start + i] * std::cos(w); total += last[start + i] * last[start + i];
    }
    const double kept = 2.0 * (s * s + c * c) / (double) length;
    tone.noise = 10.0 * std::log10(std::max(1.0e-12, (total - kept) / total));
    return tone;
}

static void testRates()
{
    const auto at = [](double rate) { return [rate](double) { return rate; }; };
    const auto change = [](double a, double b) { return [=](double t) { return t < 4.0 ? a : b; }; };
    const auto show = [](const std::string& name, const Tone& t)
    {
        std::cout << name << ": " << t.pitch << " Hz, other content " << t.noise << " dB, longest gap " << t.longestGap * 1000 << " ms\n";
    };
    for (const auto& [from, to] : {std::pair {44100.0, 48000.0}, {48000.0, 44100.0}, {96000.0, 44100.0}, {44100.0, 192000.0}, {192000.0, 48000.0}})
    {
        const auto t = across(at(from), at(to));
        show(std::to_string((int) from) + " to " + std::to_string((int) to), t);
        CHECK(std::abs(t.pitch - 440.0) < 1.0 && t.noise < -60.0 && t.longestGap < 0.005);
    }
    for (const auto& [before, after] : {std::pair {48000.0, 44100.0}, {44100.0, 96000.0}})
    {
        const auto sender = across(change(before, after), at(48000.0));
        show("sender changes " + std::to_string((int) before) + " to " + std::to_string((int) after), sender);
        CHECK(std::abs(sender.pitch - 440.0) < 1.0 && sender.noise < -60.0 && sender.longestGap < live::liveLeastDelaySeconds + 0.15);
        const auto listener = across(at(48000.0), change(before, after));
        show("listener changes " + std::to_string((int) before) + " to " + std::to_string((int) after), listener);
        CHECK(std::abs(listener.pitch - 440.0) < 1.0 && listener.noise < -60.0 && listener.longestGap < 0.05);
    }
    const auto damaged = across(at(48000.0), at(48000.0), true);
    show("damaged samples", damaged);
    CHECK(damaged.finite && std::abs(damaged.pitch - 440.0) < 1.0);
}

// Uncompressed audio stops at the first refusal, is tried again at doubling intervals, and starts over after it held.
static void testQualityChoice()
{
    live::QualityChoice choice;
    // capacity says whether the connection has room at that time; returns when uncompressed audio was refused.
    const auto refusals = [&](double from, double to, const std::function<bool(double)>& capacity)
    {
        std::vector<double> times;
        for (double t = from; t < to; t += 0.005)
            if (choice.uncompressed(t) && !capacity(t)) { choice.refused(t); times.push_back(t); }
        return times;
    };
    const auto never = refusals(0.0, 100.0, [](double) { return false; });
    CHECK(never.size() == 8); // at 0, 1, 3, 7, 15, 31, 61 and 91 s
    for (size_t i = 1; i < never.size(); ++i)
        CHECK(std::abs(never[i] - never[i - 1] - std::min(30.0, std::pow(2.0, (double) i - 1.0))) < 0.02);
    CHECK(refusals(100.0, 200.0, [](double) { return true; }).empty());
    CHECK(choice.uncompressed(200.0));
    const auto again = refusals(200.0, 201.5, [](double) { return false; });
    CHECK(again.size() == 2); // the wait is short again
}

int main()
{
    testQualityChoice();
    testRates();
    const auto report = [](const char* name, const Result& r)
    {
        std::cout << name << ": exact " << r.exact << " %, audible " << r.audible << " %, delay " << r.firstDelay * 1000 << " then "
                  << r.delay * 1000 << " ms, worst error " << r.error << ", preview " << r.preview << ", missing " << r.missing
                  << ", corrections " << r.moves << ", cpu " << r.cpu << " %\n";
    };
    const auto steady = [](double) { return 0.03; };
    const auto during = [](double from, double to, double then) { return [=](double t) { return t >= from && t < to ? then : 0.03; }; };
    for (const double rate : {48000.0, 44100.0, 96000.0})
    {
        std::cout << rate << " Hz\n";
        const auto good = run(rate, {steady, steady});
        report("  steady", good);
        CHECK(good.exact == 100.0 && good.moves == 0);
        CHECK(good.delay > live::liveLeastDelaySeconds && good.delay < live::liveLeastDelaySeconds + 0.06);

        const auto large = run(rate, {steady, steady, 0.0, 20.0, 2048});
        report("  steady, 2048-frame blocks", large);
        CHECK(large.audible == 100.0 && large.missing == 0);

        juce::Random random(3);
        const auto uneven = [&](double) { return 0.03 + 0.04 * random.nextDouble(); };
        const auto rough = run(rate, {uneven, uneven});
        report("  0 to 40 ms uneven", rough);
        CHECK(rough.exact == 100.0 && std::abs(rough.delay - good.delay) < 0.05); // the usual delay covers it

        const auto cut = run(rate, {during(5.0, 7.0, -1.0), steady});
        report("  uncompressed cut for 2 s", cut);
        CHECK(cut.audible == 100.0 && cut.missing == 0);
        CHECK(cut.exact > 85.0 && cut.exact < 91.0); // 2 of 19 s
        CHECK(cut.error < 0.1);                      // the preview is in step with the frames it stands in for

        const auto slow = run(rate, {during(5.0, 7.0, 1.5), steady});
        report("  uncompressed 1.5 s late", slow);
        CHECK(slow.audible == 100.0);

        // Both paths become uneven and recover: the delay grows and comes back down while a tone is sounding.
        const auto burst = [&](double t) { return t >= 5.0 && t < 9.0 ? 0.03 + 0.8 * random.nextDouble() : 0.03; };
        const auto recovers = run(rate, {burst, burst, 0.0, 35.0});
        report("  800 ms uneven for 4 s", recovers);
        CHECK(recovers.moves > 0 && recovers.delay < good.delay + 0.045);

        for (const double drift : {0.0003, -0.0003})
        {
            const auto drifting = run(rate, {steady, steady, drift, 120.0});
            report(drift > 0 ? "  sender's clock 300 ppm fast" : "  sender's clock 300 ppm slow", drifting);
            CHECK(drifting.audible == 100.0 && drifting.missing == 0 && drifting.moves > 0);
            CHECK(std::abs(drifting.delay - good.delay) < 0.045);
        }

        const auto alone = run(rate, {during(5.0, 7.0, -1.0), [](double) { return -1.0; }});
        report("  same cut without preview", alone); // the control: the cut is audible when nothing covers it
        CHECK(alone.audible < 92.0);
    }
    std::cout << (failures == 0 ? "timeline test passed\n" : "timeline test FAILED\n");
    return failures;
}
