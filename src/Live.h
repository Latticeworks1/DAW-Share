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
// audio, counted in frames at the sender's rate. The listener keeps one timeline: the preview, which is never resent,
// fills it first and the uncompressed frames replace it wherever they arrive before they are due.
//
// A preview packet is a 32-bit sequence number, the 32-bit sender rate (0 for a take), the 64-bit position, and one
// 10 ms Opus frame at 48 kHz stereo. A live packet is the 32-bit sender rate, the 64-bit position, and interleaved
// stereo 32-bit floats exactly as they arrived at the plugin input.
namespace live
{
constexpr int blockFrames = 240;            // what the recorder thread takes from the capture queue at a time
constexpr int previewRate = 48000;
constexpr int previewFrames = 480;          // 10 ms
constexpr int previewBitrate = 96000;
constexpr size_t previewHeaderBytes = 16;
constexpr size_t liveHeaderBytes = 12;
constexpr double longestTakeSeconds = 30.0 * 60.0;

// Audio thread to sender thread.
class Capture
{
public:
    std::atomic<bool> active {false};

    void push(const juce::AudioBuffer<float>& buffer)
    {
        if (!active || buffer.getNumChannels() == 0) return;
        const auto* left = buffer.getReadPointer(0);
        const auto* right = buffer.getReadPointer(juce::jmin(1, buffer.getNumChannels() - 1));
        const auto scope = fifo.write(buffer.getNumSamples()); // a full queue drops the newest audio
        int source = 0;
        scope.forEach([&](int index) { data[(size_t) index * 2] = left[source]; data[(size_t) index * 2 + 1] = right[source]; ++source; });
    }

    int ready() const { return fifo.getNumReady(); }

    int pop(float* out, int frames)
    {
        const auto scope = fifo.read(juce::jmin(frames, fifo.getNumReady()));
        int written = 0;
        scope.forEach([&](int index) { out[written * 2] = data[(size_t) index * 2]; out[written * 2 + 1] = data[(size_t) index * 2 + 1]; ++written; });
        return written;
    }

private:
    static constexpr int capacity = 1 << 19;
    juce::AbstractFifo fifo {capacity};
    std::vector<float> data = std::vector<float>((size_t) capacity * 2);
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

    // position is that of the first frame in the sender's audio; wireRate is 0 for the preview of a take.
    void push(const float* frames, int count, double rate, uint64_t position, uint32_t wireRate,
              const std::function<void(const std::byte*, size_t)>& send)
    {
        if (codec == nullptr || rate <= 0.0) return;
        if (!pending[0].empty() && position != front + pending[0].size()) reset(); // the input is not continuous
        if (pending[0].empty()) front = position;
        for (int i = 0; i < count; ++i) { pending[0].push_back(frames[i * 2]); pending[1].push_back(frames[i * 2 + 1]); }
        const double ratio = rate / previewRate;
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
    int lookahead = 312;
};

// Network thread to audio thread, with a 100 ms cushion against jitter and resampling to the listener's rate.
class Player
{
public:
    void push(const float* frames, int count)
    {
        const auto end = writeFrame.load(), begin = readFrame.load();
        if (count <= 0 || end + (uint64_t) count - begin >= capacity) return;
        for (int i = 0; i < count * 2; ++i)
            data[(size_t) (((end + (uint64_t) (i / 2)) % capacity) * 2 + (uint64_t) (i % 2))] = frames[i];
        sourceRate = (double) previewRate;
        writeFrame = end + (uint64_t) count;
    }

    // Audio thread. Adds the incoming audio on top of what is already in the buffer.
    void mix(juce::AudioBuffer<float>& buffer, double hostRate)
    {
        const auto end = writeFrame.load();
        const double rate = sourceRate.load();
        if (hostRate <= 0.0 || rate <= 0.0) return;
        const double target = rate * 0.1;
        double available = (double) end - position;
        if (flushRequested.exchange(false)) { position = (double) end; playing = false; available = 0.0; }
        if (!playing && available < target) return;
        playing = true;
        if (available > rate * 0.5) { position = (double) end - target; available = target; } // fell behind
        // Up to 0.5 percent faster or slower keeps the cushion steady while the two clocks drift.
        const double step = rate / hostRate * (1.0 + juce::jlimit(-0.005, 0.005, (available - target) / target * 0.01));
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const auto first = (uint64_t) position;
            if (first + 1 >= end) { playing = false; break; }
            const auto fraction = (float) (position - (double) first);
            for (int channel = 0; channel < juce::jmin(2, buffer.getNumChannels()); ++channel)
            {
                const float a = data[(size_t) ((first % capacity) * 2) + (size_t) channel];
                const float b = data[(size_t) (((first + 1) % capacity) * 2) + (size_t) channel];
                buffer.addSample(channel, i, a + (b - a) * fraction);
            }
            position += step;
        }
        readFrame = (uint64_t) position;
    }

    void flush() { flushRequested = true; }

private:
    static constexpr uint64_t capacity = 1 << 18;
    std::vector<float> data = std::vector<float>((size_t) capacity * 2);
    std::atomic<uint64_t> writeFrame {0}, readFrame {0};
    std::atomic<double> sourceRate {0.0};
    std::atomic<bool> flushRequested {false};
    double position = 0.0; // audio thread only
    bool playing = false;
};

constexpr double liveCushionSeconds = 0.25;     // starting delay; it grows when playback runs short
constexpr double liveMostCushionSeconds = 1.0;
constexpr double liveSlackSeconds = 1.0;        // further beyond the delay than this, playback jumps forward
constexpr double liveWindowSeconds = 0.2;       // uncompressed audio in flight beyond this and a round trip is skipped
constexpr float liveQuietLevel = 0.001f;        // the delay is only adjusted while the audio is below this

// Network threads to audio thread. Frames are stored by their position in the sender's audio. At the sender's sample
// rate they are added unaltered; at any other rate they are resampled with a windowed sinc. The delay follows the
// connection and the drift between the two clocks by skipping or holding only near-silent audio.
class Timeline
{
public:
    void push(const std::byte* bytes, size_t size)
    {
        if (size < liveHeaderBytes + 2 * sizeof(float)) return;
        uint32_t rate = 0;
        uint64_t at = 0;
        std::memcpy(&rate, bytes, 4);
        std::memcpy(&at, bytes + 4, 8);
        const auto count = (size - liveHeaderBytes) / (2 * sizeof(float));
        const auto* samples = bytes + liveHeaderBytes;
        write(rate, at, count, true, [samples](size_t i, float* frame) { std::memcpy(frame, samples + i * 2 * sizeof(float), 2 * sizeof(float)); });
    }

    // One decoded preview frame, 48 kHz interleaved stereo.
    void pushPreview(const float* decoded, int frames, uint32_t rate, uint64_t at)
    {
        if (frames <= 0 || rate < 8000 || rate > 384000) return;
        const double step = (double) previewRate / rate;
        const auto count = (size_t) std::llround(frames / step);
        write(rate, at, count, false, [decoded, frames, step](size_t i, float* frame)
        {
            const double where = (double) i * step;
            const int first = juce::jmin((int) where, frames - 1), second = juce::jmin(first + 1, frames - 1);
            const auto fraction = (float) (where - first);
            for (int ch = 0; ch < 2; ++ch) frame[ch] = decoded[first * 2 + ch] + (decoded[second * 2 + ch] - decoded[first * 2 + ch]) * fraction;
        });
    }

    // Audio thread. Adds the incoming audio on top of what is already in the buffer.
    void mix(juce::AudioBuffer<float>& buffer, double hostRate)
    {
        const auto restart = generation.load(std::memory_order_acquire);
        if (restart != seen)
        {
            seen = restart;
            position = restartAt.load();
            readFrame = position;
            playing = rolling = false;
            ranShort = false;
        }
        const auto end = writeEnd.load();
        const double rate = sourceRate.load();
        const int samples = buffer.getNumSamples();
        if (hostRate <= 0.0 || rate <= 0.0) return;
        blockFrames_ = (uint64_t) std::ceil(samples * rate / hostRate) + 64;
        const uint64_t ahead = end > position ? end - position : 0;
        if (!playing)
        {
            if (ahead < (uint64_t) (rate * cushion))
            {
                if (ranShort) silentSeconds += samples / hostRate;
                return;
            }
            if (ranShort && silentSeconds < 2.0) cushion = juce::jmin(liveMostCushionSeconds, cushion * 1.5); // not the end of a stream
            ranShort = false;
            playing = rolling = true;
            steadySeconds = 0.0;
            for (auto& r : resampler) r.reset();
        }
        else if ((double) ahead > rate * (cushion + liveSlackSeconds)) position = end - (uint64_t) (rate * cushion);

        steadySeconds += samples / hostRate;
        if (steadySeconds > 30.0) { cushion = juce::jmax(liveCushionSeconds, cushion - 0.05); steadySeconds = 0.0; }

        const int channels = juce::jmin(2, buffer.getNumChannels());
        const double ratio = rate / hostRate;
        const bool direct = std::abs(rate - hostRate) < 0.5;
        for (int done = 0; done < samples && playing;)
        {
            const int wanted = juce::jmin(samples - done, 512);
            const auto needed = direct ? (uint64_t) wanted : (uint64_t) std::ceil(wanted * ratio) + 2;
            if (end < position + needed || needed > scratchFrames) { runShort(); break; }
            float peak = 0.0f;
            uint64_t previews = 0, gaps = 0;
            for (uint64_t i = 0; i < needed; ++i)
            {
                const auto frame = position + i;
                const auto tag = tags[(size_t) (frame % capacity)].load(std::memory_order_acquire);
                const bool present = (tag >> 1) == frame + 1;
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float v = present ? data[(size_t) (frame % capacity) * 2 + (size_t) ch] : 0.0f;
                    scratch[(size_t) ch][(size_t) i] = v;
                    peak = juce::jmax(peak, std::abs(v));
                }
                if (!present) ++gaps; else if ((tag & 1) == 0) ++previews;
            }
            if (peak < liveQuietLevel)
            {
                const double level = (double) (end - position), target = rate * cushion, margin = rate * 0.05;
                if (level > target + margin) { position += needed; continue; } // too far behind: skip silence
                if (level < target - margin) { done += wanted; continue; }     // running ahead: hold the silence
            }
            int used = wanted;
            for (int ch = 0; ch < channels; ++ch)
            {
                if (direct) buffer.addFrom(ch, done, scratch[(size_t) ch].data(), wanted);
                else used = resampler[ch].processAdding(ratio, scratch[(size_t) ch].data(), buffer.getWritePointer(ch, done), wanted, 1.0f);
            }
            previewPlayed += previews;
            missingPlayed += gaps;
            position += (uint64_t) used;
            done += wanted;
        }
        readFrame = position;
    }

    // Reading thread. After a change of reader, drops what piled up while nothing was reading.
    void catchUp()
    {
        const auto end = writeEnd.load();
        const auto keep = (uint64_t) (sourceRate.load() * cushion);
        if (end > position + keep) position = end - keep;
        readFrame = position;
    }

    // Discards what has arrived so far, not what arrives after this call.
    void flush() { std::lock_guard<std::mutex> guard(writers); restartFrom(writeEnd.load()); }

    uint64_t previewFramesArrived() const { return previewArrived; }
    uint64_t previewFramesPlayed() const { return previewPlayed; }
    uint64_t missingFramesPlayed() const { return missingPlayed; }

private:
    static constexpr uint64_t capacity = 1 << 20, scratchFrames = 1 << 15;

    void runShort()
    {
        playing = rolling = false;
        ranShort = true;
        silentSeconds = 0.0;
    }

    void restartFrom(uint64_t at)
    {
        restartAt = at;
        generation.fetch_add(1, std::memory_order_release);
    }

    template <typename Read>
    void write(uint32_t rate, uint64_t at, size_t count, bool exact, Read read)
    {
        if (rate < 8000 || rate > 384000 || count == 0 || count > scratchFrames) return;
        std::lock_guard<std::mutex> guard(writers);
        if (!exact) previewArrived += count;
        const auto end = writeEnd.load();
        const auto jump = (uint64_t) rate * 5;
        const bool fresh = sourceRate.load() != rate || at > end + jump || at + jump < end; // another stream
        if (fresh)
        {
            sourceRate = rate;
            writeEnd = at;
            readFrame = at;
            restartFrom(at);
        }
        const auto reading = readFrame.load();
        // While the audio thread is reading, the block it may be copying is left alone.
        const auto earliest = reading + (rolling.load() ? blockFrames_.load() : 0);
        for (size_t i = 0; i < count; ++i)
        {
            const auto frame = at + i;
            if (frame < earliest || frame >= reading + capacity) continue; // already due, or too far ahead
            auto& tag = tags[(size_t) (frame % capacity)];
            const auto old = tag.load(std::memory_order_relaxed);
            if (!exact && old == (((frame + 1) << 1) | 1)) continue;
            float pair[2];
            read(i, pair);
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
    std::atomic<uint64_t> writeEnd {0}, readFrame {0}, restartAt {0}, blockFrames_ {4096}, previewPlayed {0}, missingPlayed {0}, previewArrived {0};
    std::atomic<uint32_t> sourceRate {0}, generation {0};
    std::atomic<bool> rolling {false};
    // audio thread only
    uint64_t position = 0;
    uint32_t seen = 0;
    bool playing = false, ranShort = false;
    double cushion = liveCushionSeconds, silentSeconds = 0.0, steadySeconds = 0.0;
};

// Network thread. A short gap in the sequence is concealed by the codec; late and repeated packets are dropped.
class PreviewDecoder
{
public:
    PreviewDecoder(Player& output, Timeline& liveTimeline) : player(output), timeline(liveTimeline)
    {
        int error = 0;
        codec = opus_decoder_create(previewRate, 2, &error);
    }
    ~PreviewDecoder() { if (codec != nullptr) opus_decoder_destroy(codec); }

    void push(const std::byte* bytes, size_t size)
    {
        std::lock_guard<std::mutex> guard(lock);
        if (codec == nullptr || size <= previewHeaderBytes) return;
        uint32_t sequence = 0, rate = 0;
        uint64_t at = 0;
        std::memcpy(&sequence, bytes, 4);
        std::memcpy(&rate, bytes + 4, 4);
        std::memcpy(&at, bytes + 8, 8);
        if (started && sequence <= newest && newest - sequence < 1000) return;
        float frames[previewFrames * 2];
        // behind counts the frames between a concealed packet and this one.
        const auto play = [&](int count, uint32_t behind)
        {
            if (rate == 0) return player.push(frames, count);
            const auto back = (uint64_t) std::llround((double) behind * previewFrames * rate / previewRate);
            if (at >= back) timeline.pushPreview(frames, count, rate, at - back);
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
        player.flush();
    }

private:
    Player& player;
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
