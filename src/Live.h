#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <opus.h>

#include <array>
#include <atomic>
#include <cstring>
#include <functional>
#include <mutex>
#include <vector>

// A take is recorded from the plugin input to a 32-bit float WAV on the sender's disk and is delivered when recording
// stops. While it is being recorded, an Opus preview of the same input is sent on the lossy channel. The file never
// passes through the preview path, so lost packets cannot damage it. The audio thread only touches preallocated ring
// buffers; encoding, networking and disk work run elsewhere.
//
// While live, the uncompressed input and the preview are sent together and both carry their position in the sender's
// audio, counted in frames at the sender's rate. The listener keeps one timeline: the preview fills it first and the
// uncompressed frames replace it wherever they arrive before they are due. While the connection has no room for the
// uncompressed audio, the preview is sent alone at a higher bitrate.
//
// A preview packet is a 32-bit sequence number, the 32-bit sender rate, the 64-bit position, and one
// 10 ms Opus frame at 48 kHz stereo. A live packet is the 32-bit sender rate, the 64-bit position, and interleaved
// stereo 32-bit floats exactly as they arrived at the plugin input.
namespace live
{
constexpr int blockFrames = 240;            // what the recorder thread takes from the capture queue at a time
constexpr int previewRate = 48000;
constexpr int previewFrames = 480;          // 10 ms
constexpr int previewBitrate = 96000;       // while it only covers for uncompressed audio that is late
constexpr int previewAloneBitrate = 256000; // while it is all that is sent
constexpr size_t previewHeaderBytes = 16;
constexpr size_t liveHeaderBytes = 12;
constexpr double longestTakeSeconds = 30.0 * 60.0;

// Audio thread to sender thread. Every frame carries its sample rate, so audio queued before the DAW changes its rate
// is not mistaken for audio at the new one.
class Capture
{
public:
    std::atomic<bool> active {false};

    void push(const juce::AudioBuffer<float>& buffer, double rate)
    {
        if (!active || buffer.getNumChannels() == 0 || rate <= 0.0) return;
        const auto* left = buffer.getReadPointer(0);
        const auto* right = buffer.getReadPointer(juce::jmin(1, buffer.getNumChannels() - 1));
        const auto scope = fifo.write(buffer.getNumSamples()); // a full queue drops the newest audio
        int source = 0;
        scope.forEach([&](int index) { data[(size_t) index] = {left[source], right[source], (float) rate}; ++source; });
    }

    int ready() const { return fifo.getNumReady(); }

    // Interleaved frames that share one sample rate.
    int pop(float* out, int frames, double& rate)
    {
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0, taken = 0;
        fifo.prepareToRead(juce::jmin(frames, fifo.getNumReady()), start1, size1, start2, size2);
        for (; taken < size1 + size2; ++taken)
        {
            const auto& frame = data[(size_t) (taken < size1 ? start1 + taken : start2 + taken - size1)];
            if (taken == 0) rate = frame.rate;
            else if (std::abs(frame.rate - rate) > 0.5) break;
            out[taken * 2] = frame.left;
            out[taken * 2 + 1] = frame.right;
        }
        fifo.finishedRead(taken);
        return taken;
    }

private:
    struct Frame { float left, right, rate; };
    static constexpr int capacity = 1 << 18; // more than a second at any rate
    juce::AbstractFifo fifo {capacity};
    std::vector<Frame> data = std::vector<Frame>((size_t) capacity);
};

// Recorder thread only. Resamples to 48 kHz when the project runs at another rate.
class PreviewEncoder
{
public:
    PreviewEncoder()
    {
        int error = 0;
        codec = opus_encoder_create(previewRate, 2, OPUS_APPLICATION_AUDIO, &error);
        if (codec != nullptr) opus_encoder_ctl(codec, OPUS_SET_BITRATE(previewBitrate));
        reset();
    }
    ~PreviewEncoder() { if (codec != nullptr) opus_encoder_destroy(codec); }

    void reset()
    {
        for (auto& channel : pending) channel.clear();
        for (auto& r : resampler) r.reset();
        if (codec != nullptr)
        {
            opus_encoder_ctl(codec, OPUS_RESET_STATE);
            opus_int32 samples = 0;
            opus_encoder_ctl(codec, OPUS_GET_LOOKAHEAD(&samples));
            lookahead = samples;
        }
    }

    void setBitrate(int bitsPerSecond)
    {
        if (codec == nullptr || bitsPerSecond == bitrate) return;
        bitrate = bitsPerSecond;
        opus_encoder_ctl(codec, OPUS_SET_BITRATE(bitrate));
    }

    // position is that of the first frame in the sender's audio.
    void push(const float* frames, int count, double rate, uint64_t position,
              const std::function<void(const std::byte*, size_t)>& send)
    {
        if (codec == nullptr || rate <= 0.0) return;
        if (position != next || std::abs(rate - lastRate) > 0.5) reset(); // the input is not continuous
        next = position + (uint64_t) count;
        lastRate = rate;
        if (pending[0].empty()) front = position;
        for (int i = 0; i < count; ++i) { pending[0].push_back(frames[i * 2]); pending[1].push_back(frames[i * 2 + 1]); }
        const double ratio = rate / previewRate;
        const auto wireRate = (uint32_t) std::llround(rate);
        const bool direct = std::abs(rate - previewRate) < 0.5;
        const int needed = direct ? previewFrames : (int) std::ceil(previewFrames * ratio) + 8;
        while ((int) pending[0].size() >= needed)
        {
            float block[2][previewFrames];
            int used = previewFrames;
            for (int ch = 0; ch < 2; ++ch)
            {
                if (direct) std::copy_n(pending[ch].begin(), previewFrames, block[ch]);
                else used = resampler[ch].process(ratio, pending[ch].data(), block[ch], previewFrames);
            }
            // What the decoder returns for this packet lags the input by the codec's and the resampler's delay.
            const auto delay = (uint64_t) std::llround(lookahead * ratio + (direct ? 0.0 : 2.0));
            const uint64_t at = front > delay ? front - delay : 0;
            for (auto& channel : pending) channel.erase(channel.begin(), channel.begin() + used);
            front += (uint64_t) used;
            float interleaved[previewFrames * 2];
            for (int i = 0; i < previewFrames; ++i) { interleaved[i * 2] = block[0][i]; interleaved[i * 2 + 1] = block[1][i]; }
            unsigned char packet[previewHeaderBytes + 1000];
            const auto bytes = opus_encode_float(codec, interleaved, previewFrames, packet + previewHeaderBytes, 1000);
            if (bytes <= 0) continue;
            ++sequence;
            std::memcpy(packet, &sequence, 4);
            std::memcpy(packet + 4, &wireRate, 4);
            std::memcpy(packet + 8, &at, 8);
            send(reinterpret_cast<const std::byte*>(packet), previewHeaderBytes + (size_t) bytes);
        }
    }

private:
    OpusEncoder* codec = nullptr;
    std::vector<float> pending[2];
    juce::LagrangeInterpolator resampler[2];
    uint32_t sequence = 0;
    uint64_t front = 0; // position of pending[..][0]
    uint64_t next = 0;
    double lastRate = 0.0;
    int lookahead = 312;
    int bitrate = previewBitrate;
};

// Sender thread only. Decides whether uncompressed audio is sent. Once a block does not fit through the connection, the
// ones after it will not either, and what is already queued delays the preview; so the preview is sent alone for a while
// and then uncompressed audio is tried again. Each attempt that fails soon doubles the wait before the next.
class QualityChoice
{
public:
    static constexpr double shortestWait = 1.0, longestWait = 30.0;

    void reset() { wait = shortestWait; until = 0.0; since = -1.0; }

    bool uncompressed(double now)
    {
        if (now < until) return false;
        if (since < 0.0) since = now;
        return true;
    }

    // The block offered at this time was refused.
    void refused(double now)
    {
        if (now - since > longestWait) wait = shortestWait;
        until = now + wait;
        wait = juce::jmin(wait * 2.0, longestWait);
        since = -1.0;
    }

private:
    double wait = shortestWait, until = 0.0, since = -1.0;
};

constexpr double liveLeastDelaySeconds = 0.5;   // covers a resent packet, and the queue that empties when quality drops
constexpr double liveMostDelaySeconds = 1.0;    // arrivals more uneven than this are heard as gaps
constexpr double liveMostExactDelaySeconds = 0.15; // the delay accepted for uncompressed audio when the preview is on time
constexpr double liveSlackSeconds = 1.0;        // further beyond the delay than this, playback jumps forward
constexpr double liveWindowSeconds = 0.2;       // uncompressed audio in flight beyond this and a round trip is skipped
constexpr double liveStepSeconds = 0.03;        // the most one correction of the delay moves
constexpr double liveFadeSeconds = 0.01;
constexpr float liveLoudest = 4.0f;             // 12 dB over full scale; beyond this it is damage, not music

// How unevenly packets arrive, which is the delay that playback needs. A frame can be played on time if the delay is at
// least its transit minus the shortest transit, so clock offset between the computers cancels. The largest value of each
// of the last ten seconds is kept and the second largest of those is used: a single spike is ignored, a recurring one is
// not. Uneven preview arrival counts in full because it causes gaps; uneven uncompressed arrival only up to a limit.
class ArrivalSpread
{
public:
    void reset() { count = 0; }

    void add(double now, double start, double end, bool exact)
    {
        if (count == 0) { began = now; second = now; current = 0; seconds = {}; }
        else if (now - last > 0.5) { reset(); add(now, start, end, exact); return; } // the sender paused
        last = now;
        ++count;
        while (now - second >= 1.0) { second += 1.0; current = (current + 1) % seconds.size(); seconds[current] = {}; }
        auto& s = seconds[current];
        s.least = juce::jmin(s.least, now - end);
        auto& most = exact ? s.mostExact : s.mostPreview;
        most = juce::jmax(most, now - start);
    }

    bool ready() const { return count > 0 && last - began >= 0.1; }

    double delay() const
    {
        double least = none;
        for (const auto& s : seconds) least = juce::jmin(least, s.least);
        const auto needed = [&](double Second::* most)
        {
            double first = 0.0, next = 0.0;
            int filled = 0;
            for (const auto& s : seconds)
            {
                if (s.*most == -none) continue;
                ++filled;
                const double v = s.*most - least;
                if (v > first) { next = first; first = v; } else next = juce::jmax(next, v);
            }
            return filled > 1 ? next : first;
        };
        return juce::jlimit(0.0, liveMostDelaySeconds,
                            juce::jmax(needed(&Second::mostPreview), juce::jmin(needed(&Second::mostExact), liveMostExactDelaySeconds)));
    }

private:
    static constexpr double none = 1.0e12;
    struct Second { double least = none, mostExact = -none, mostPreview = -none; };
    std::array<Second, 10> seconds;
    size_t current = 0;
    uint64_t count = 0;
    double began = 0.0, last = 0.0, second = 0.0;
};

// Network threads to audio thread. Frames are stored by their position in the sender's audio. At the sender's sample
// rate they are added unaltered; at any other rate they are resampled with a windowed sinc. The delay follows
// ArrivalSpread and the drift between the two clocks: when it is off by more than a margin, playback crossfades to a
// similar-sounding point a few milliseconds away. Between corrections nothing is altered.
class Timeline
{
public:
    static double clock() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

    void push(const std::byte* bytes, size_t size, double now = clock())
    {
        if (size < liveHeaderBytes + 2 * sizeof(float)) return;
        uint32_t rate = 0;
        uint64_t at = 0;
        std::memcpy(&rate, bytes, 4);
        std::memcpy(&at, bytes + 4, 8);
        const auto count = (size - liveHeaderBytes) / (2 * sizeof(float));
        const auto* samples = bytes + liveHeaderBytes;
        write(rate, at, count, true, now, [samples](size_t i, float* frame) { std::memcpy(frame, samples + i * 2 * sizeof(float), 2 * sizeof(float)); });
    }

    // One decoded preview frame, 48 kHz interleaved stereo.
    void pushPreview(const float* decoded, int frames, uint32_t rate, uint64_t at, double now = clock())
    {
        if (frames <= 0 || rate < 8000 || rate > 384000) return;
        const double step = (double) previewRate / rate;
        const auto count = (size_t) std::llround(frames / step);
        write(rate, at, count, false, now, [decoded, frames, step](size_t i, float* frame)
        {
            const double where = (double) i * step;
            const int first = juce::jmin((int) where, frames - 1), second = juce::jmin(first + 1, frames - 1);
            const auto fraction = (float) (where - first);
            for (int ch = 0; ch < 2; ++ch) frame[ch] = decoded[first * 2 + ch] + (decoded[second * 2 + ch] - decoded[first * 2 + ch]) * fraction;
        });
    }

    // Audio thread. Adds the incoming audio on top of what is already in the buffer. True if there was any to play.
    bool mix(juce::AudioBuffer<float>& buffer, double hostRate)
    {
        const auto restart = generation.load(std::memory_order_acquire);
        if (restart != seen)
        {
            seen = restart;
            position = restartAt.load();
            readFrame = position;
            playing = rolling = false;
        }
        const auto end = writeEnd.load();
        const double rate = sourceRate.load();
        const int samples = buffer.getNumSamples();
        if (hostRate <= 0.0 || rate <= 0.0 || samples == 0) return false;
        if (std::abs(hostRate - lastHostRate) > 0.5) { lastHostRate = hostRate; for (auto& r : resampler) r.reset(); }
        blockFrames_ = (uint64_t) std::ceil(samples * rate / hostRate) + 64;
        // One block is about to be read, and in the next a preview frame can no longer be replaced.
        const double target = rate * juce::jmax(liveLeastDelaySeconds, spread.load()) + 2.0 * (double) blockFrames_.load();
        wanted_ = target / rate;
        const double ahead = end > position ? (double) (end - position) : 0.0;
        if (!playing)
        {
            if (!measured || ahead < target) return false;
            position = end - (uint64_t) target;
            playing = rolling = true;
            fadeLeft = 0;
            level = 0.0;
            levelSeconds = 0.0;
            for (auto& r : resampler) r.reset();
        }
        else if (ahead > target + rate * liveSlackSeconds) { position = end - (uint64_t) target; fadeLeft = 0; }
        else
        {
            level = juce::jmax(level, ahead);
            levelSeconds += samples / hostRate;
            if (levelSeconds >= 1.0)
            {
                // The delay may fall short by the one spare block it contains; beyond that, audio would arrive too late.
                const double spare = juce::jmin(rate * 0.02, (double) blockFrames_.load());
                if (level > target + rate * 0.02 || level < target - spare) moveBy(level - target, rate, end);
                level = 0.0;
                levelSeconds = 0.0;
            }
        }

        const int channels = juce::jmin(2, buffer.getNumChannels());
        const double ratio = rate / hostRate;
        const bool direct = std::abs(rate - hostRate) < 0.5;
        bool played = false;
        for (int done = 0; done < samples;)
        {
            const int wanted = juce::jmin(samples - done, 512);
            const auto needed = direct ? (uint64_t) wanted : (uint64_t) std::ceil(wanted * ratio) + 2;
            if (end < position + needed || needed > scratchFrames) { playing = rolling = false; if (!broken) ++gaps_; broken = true; break; } // ran short
            fetch(needed);
            int used = wanted;
            for (int ch = 0; ch < channels; ++ch)
            {
                if (direct) buffer.addFrom(ch, done, scratch[(size_t) ch].data(), wanted);
                else used = resampler[ch].processAdding(ratio, scratch[(size_t) ch].data(), buffer.getWritePointer(ch, done), wanted, 1.0f);
            }
            position += (uint64_t) used;
            fadeFrom += (uint64_t) used;
            fadeLeft -= juce::jmin(fadeLeft, (uint64_t) used);
            done += wanted;
            played = true;
        }
        readFrame = position;
        return played;
    }

    // Reading thread. After a change of reader, drops what piled up while nothing was reading.
    void catchUp()
    {
        const auto end = writeEnd.load();
        const auto keep = (uint64_t) (sourceRate.load() * wanted_);
        if (end > position + keep) { position = end - keep; fadeLeft = 0; }
        readFrame = position;
    }

    // Discards what has arrived so far, not what arrives after this call.
    void flush() { std::lock_guard<std::mutex> guard(writers); streamStart = 0; restartFrom(writeEnd.load()); }

    uint64_t nextFrame() const { return readFrame; }
    uint64_t corrections() const { return moves; }
    uint64_t previewFramesArrived() const { return previewArrived; }
    uint64_t previewFramesPlayed() const { return previewPlayed; }
    uint64_t missingFramesPlayed() const { return missingPlayed; }
    uint64_t framesPlayed() const { return allPlayed; }
    uint64_t dropouts() const { return gaps_; } // times the sound broke off, including when the sender stops
    // How far behind the newest audio received playback is.
    double delaySeconds() const
    {
        const auto end = writeEnd.load(), reading = readFrame.load();
        const auto rate = sourceRate.load();
        return rate > 0 && end > reading ? (double) (end - reading) / rate : 0.0;
    }

private:
    static constexpr uint64_t capacity = 1 << 20, scratchFrames = 1 << 15;

    void restartFrom(uint64_t at)
    {
        arrivals.reset();
        measured = false;
        restartAt = at;
        generation.fetch_add(1, std::memory_order_release);
    }

    // 0 missing, 1 preview, 2 uncompressed
    int frameAt(uint64_t frame, float* pair) const
    {
        const auto slot = (size_t) (frame % capacity);
        const auto tag = tags[slot].load(std::memory_order_acquire);
        const bool present = (tag >> 1) == frame + 1;
        for (size_t ch = 0; ch < 2; ++ch) pair[ch] = present ? data[slot * 2 + ch] : 0.0f;
        return present ? 1 + (int) (tag & 1) : 0;
    }

    void fetch(uint64_t needed)
    {
        uint64_t previews = 0, gaps = 0;
        for (uint64_t i = 0; i < needed; ++i)
        {
            float now[2], before[2];
            const int kind = frameAt(position + i, now);
            if (i < fadeLeft)
            {
                frameAt(fadeFrom + i, before);
                const auto old = (float) (fadeLeft - i) / (float) (fadeLength + 1);
                for (int ch = 0; ch < 2; ++ch) now[ch] += (before[ch] - now[ch]) * old;
            }
            for (size_t ch = 0; ch < 2; ++ch) scratch[ch][(size_t) i] = now[ch];
            if (kind == 0) ++gaps; else if (kind == 1) ++previews;
        }
        previewPlayed += previews;
        missingPlayed += gaps;
        allPlayed += needed;
        if (gaps > 0 && !broken) ++gaps_;
        broken = gaps > 0;
    }

    // Shortens (positive) or lengthens the delay by crossfading to the point, near the wanted one, that sounds most alike.
    void moveBy(double frames, double rate, uint64_t end)
    {
        const auto step = (int64_t) juce::jlimit(-rate * liveStepSeconds, rate * liveStepSeconds, frames);
        const auto reach = (int64_t) (rate * 0.005), stride = (int64_t) juce::jmax(1.0, rate / 12000.0);
        fadeLength = (uint64_t) (rate * liveFadeSeconds);
        double best = -1.0e30;
        int64_t chosen = 0;
        for (auto shift = step - reach; shift <= step + reach; shift += stride)
        {
            if ((shift > 0) != (step > 0) || shift == 0) continue;
            const auto to = (int64_t) position + shift;
            if (to < 0 || (uint64_t) to + fadeLength + blockFrames_ > end) continue;
            double product = 0.0, energy = 1.0e-9;
            for (int64_t i = 0; i < (int64_t) fadeLength; i += stride)
            {
                float a[2], b[2];
                frameAt(position + (uint64_t) i, a);
                frameAt((uint64_t) (to + i), b);
                product += (double) (a[0] + a[1]) * (b[0] + b[1]);
                energy += (double) (b[0] + b[1]) * (b[0] + b[1]);
            }
            const double score = product / std::sqrt(energy);
            if (score > best) { best = score; chosen = shift; }
        }
        if (chosen == 0) return;
        fadeFrom = position;
        fadeLeft = fadeLength;
        position = (uint64_t) ((int64_t) position + chosen);
        readFrame = position;
        ++moves;
    }

    template <typename Read>
    void write(uint32_t rate, uint64_t at, size_t count, bool exact, double now, Read read)
    {
        if (rate < 8000 || rate > 384000 || count == 0 || count > scratchFrames || at > (1ull << 52)) return;
        std::lock_guard<std::mutex> guard(writers);
        if (!exact) previewArrived += count;
        const auto end = writeEnd.load();
        const auto jump = (uint64_t) rate * 5;
        const bool fresh = sourceRate.load() != rate || at > end + jump || at + jump < end; // another stream
        if (fresh)
        {
            // Preview packets can be overtaken, so some of the previous stream may arrive after the next one began.
            if (at < streamStart && now - streamBegan < 2.0) return;
            streamStart = at;
            streamBegan = now;
            sourceRate = rate;
            writeEnd = at;
            readFrame = at;
            restartFrom(at);
        }
        arrivals.add(now, (double) at / rate, (double) (at + count) / rate, exact);
        spread = arrivals.delay();
        measured = arrivals.ready();
        const auto reading = readFrame.load();
        // The audio thread may be copying the next block, so a preview frame there is not replaced. A frame that is still
        // missing can be added at any time: it does not count as present until its tag is stored.
        const auto settled = reading + (rolling.load() ? blockFrames_.load() : 0);
        for (size_t i = 0; i < count; ++i)
        {
            const auto frame = at + i;
            if (frame < reading || frame >= reading + capacity) continue; // already due, or too far ahead
            auto& tag = tags[(size_t) (frame % capacity)];
            const auto old = tag.load(std::memory_order_relaxed);
            if ((old >> 1) == frame + 1 && (!exact || frame < settled)) continue;
            float pair[2];
            read(i, pair);
            for (auto& v : pair) v = std::isfinite(v) ? juce::jlimit(-liveLoudest, liveLoudest, v) : 0.0f;
            data[(size_t) (frame % capacity) * 2] = pair[0];
            data[(size_t) (frame % capacity) * 2 + 1] = pair[1];
            tag.store(((frame + 1) << 1) | (exact ? 1u : 0u), std::memory_order_release);
        }
        if (at + count > writeEnd.load()) writeEnd = at + count;
    }

    std::vector<float> data = std::vector<float>((size_t) capacity * 2);
    std::vector<std::atomic<uint64_t>> tags = std::vector<std::atomic<uint64_t>>((size_t) capacity);
    std::array<std::vector<float>, 2> scratch {std::vector<float>((size_t) scratchFrames), std::vector<float>((size_t) scratchFrames)};
    juce::WindowedSincInterpolator resampler[2];
    std::mutex writers;
    ArrivalSpread arrivals; // guarded by writers
    uint64_t streamStart = 0;  // guarded by writers
    double streamBegan = 0.0;  // guarded by writers
    std::atomic<uint64_t> writeEnd {0}, readFrame {0}, restartAt {0}, blockFrames_ {4096}, previewPlayed {0}, missingPlayed {0}, previewArrived {0}, moves {0}, allPlayed {0}, gaps_ {0};
    std::atomic<uint32_t> sourceRate {0}, generation {0};
    std::atomic<double> spread {0.0};
    std::atomic<bool> rolling {false}, measured {false};
    // audio thread only
    uint64_t position = 0, fadeFrom = 0, fadeLeft = 0, fadeLength = 0;
    uint32_t seen = 0;
    bool playing = false, broken = false;
    double lastHostRate = 0.0, level = 0.0, levelSeconds = 0.0, wanted_ = 0.0;
};

// Network thread. A short gap in the sequence is concealed by the codec; late and repeated packets are dropped.
class PreviewDecoder
{
public:
    explicit PreviewDecoder(Timeline& output) : timeline(output)
    {
        int error = 0;
        codec = opus_decoder_create(previewRate, 2, &error);
    }
    ~PreviewDecoder() { if (codec != nullptr) opus_decoder_destroy(codec); }

    void push(const std::byte* bytes, size_t size, double now = Timeline::clock())
    {
        std::lock_guard<std::mutex> guard(lock);
        if (codec == nullptr || size <= previewHeaderBytes) return;
        uint32_t sequence = 0, rate = 0;
        uint64_t at = 0;
        std::memcpy(&sequence, bytes, 4);
        std::memcpy(&rate, bytes + 4, 4);
        std::memcpy(&at, bytes + 8, 8);
        if (rate == 0) { rate = previewRate; at = (uint64_t) sequence * previewFrames; } // a take from 0.5.2 has no position
        if (started && sequence <= newest && newest - sequence < 1000) return;
        float frames[previewFrames * 2];
        // behind counts the frames between a concealed packet and this one.
        const auto play = [&](int count, uint32_t behind)
        {
            const auto back = (uint64_t) std::llround((double) behind * previewFrames * rate / previewRate);
            if (at >= back) timeline.pushPreview(frames, count, rate, at - back, now);
        };
        if (started && sequence > newest)
            for (uint32_t missing = juce::jmin(sequence - newest - 1, 10u); missing > 0; --missing)
                play(opus_decode_float(codec, nullptr, 0, frames, previewFrames, 0), missing);
        newest = sequence;
        started = true;
        play(opus_decode_float(codec, reinterpret_cast<const unsigned char*>(bytes) + previewHeaderBytes,
                               (opus_int32) (size - previewHeaderBytes), frames, previewFrames, 0), 0);
    }

    // For a new connection or a new take.
    void reset()
    {
        std::lock_guard<std::mutex> guard(lock);
        started = false;
        newest = 0;
        if (codec != nullptr) opus_decoder_ctl(codec, OPUS_RESET_STATE);
    }

private:
    Timeline& timeline;
    std::mutex lock;
    OpusDecoder* codec = nullptr;
    uint32_t newest = 0;
    bool started = false;
};

// Writes one take, from Record to Stop, exactly as it arrived at the plugin input. Used by the recorder thread only.
class TakeRecorder
{
public:
    explicit TakeRecorder(juce::File destination) : folder(std::move(destination)) {}

    bool add(const float* frames, int count, double sampleRate)
    {
        if (writer == nullptr && !open(sampleRate)) return false;
        juce::AudioBuffer<float> block(2, count);
        for (int i = 0; i < count; ++i) { block.setSample(0, i, frames[i * 2]); block.setSample(1, i, frames[i * 2 + 1]); }
        if (!writer->writeFromAudioSampleBuffer(block, 0, count)) return false;
        length += count;
        return true;
    }

    bool isOpen() const { return writer != nullptr; }
    double seconds() const { return rate > 0.0 ? (double) length / rate : 0.0; }
    double sampleRate() const { return rate; }

    // Returns the finished file, or an empty File when nothing was recorded.
    juce::File close()
    {
        if (writer == nullptr) return {};
        writer.reset();
        if (length == 0) { file.deleteFile(); return {}; }
        length = 0;
        return file;
    }

private:
    bool open(double sampleRate)
    {
        folder.createDirectory();
        file = folder.getChildFile("Take " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S") + ".wav").getNonexistentSibling();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (stream == nullptr) return false;
        writer = juce::WavAudioFormat().createWriterFor(stream,
            juce::AudioFormatWriterOptions().withSampleRate(sampleRate).withNumChannels(2).withBitsPerSample(32)
                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        rate = sampleRate;
        length = 0;
        return writer != nullptr;
    }

    juce::File folder, file;
    std::unique_ptr<juce::AudioFormatWriter> writer;
    double rate = 0.0;
    juce::int64 length = 0;
};
}
