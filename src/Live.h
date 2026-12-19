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
// buffers; encoding, networking and disk work run elsewhere. A preview packet is a 32-bit sequence number followed by
// one 10 ms Opus frame at 48 kHz stereo.
namespace live
{
constexpr int blockFrames = 240;            // what the recorder thread takes from the capture queue at a time
constexpr int previewRate = 48000;
constexpr int previewFrames = 480;          // 10 ms
constexpr int previewBitrate = 96000;
constexpr size_t headerBytes = 4;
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
    }
    ~PreviewEncoder() { if (codec != nullptr) opus_encoder_destroy(codec); }

    void reset()
    {
        for (auto& channel : pending) channel.clear();
        for (auto& r : resampler) r.reset();
        if (codec != nullptr) opus_encoder_ctl(codec, OPUS_RESET_STATE);
    }

    void push(const float* frames, int count, double rate, const std::function<void(const std::byte*, size_t)>& send)
    {
        if (codec == nullptr || rate <= 0.0) return;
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
            for (auto& channel : pending) channel.erase(channel.begin(), channel.begin() + used);
            float interleaved[previewFrames * 2];
            for (int i = 0; i < previewFrames; ++i) { interleaved[i * 2] = block[0][i]; interleaved[i * 2 + 1] = block[1][i]; }
            unsigned char packet[headerBytes + 1000];
            const auto bytes = opus_encode_float(codec, interleaved, previewFrames, packet + headerBytes, 1000);
            if (bytes <= 0) continue;
            ++sequence;
            std::memcpy(packet, &sequence, headerBytes);
            send(reinterpret_cast<const std::byte*>(packet), headerBytes + (size_t) bytes);
        }
    }

private:
    OpusEncoder* codec = nullptr;
    std::vector<float> pending[2];
    juce::LagrangeInterpolator resampler[2];
    uint32_t sequence = 0;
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

// A live packet is the sender's sample rate as a 32-bit integer followed by interleaved stereo 32-bit floats, exactly
// as they arrived at the plugin input.
constexpr double liveCushionSeconds = 0.5;
constexpr double liveMostSeconds = 1.5;    // further behind than this, playback jumps forward
constexpr double liveBacklogSeconds = 2.0; // unsent audio beyond this is dropped by the sender

// Network thread to audio thread. At the sender's sample rate the samples are added unaltered; the half-second cushion
// absorbs network jitter and clock drift. At any other rate they are resampled with a windowed sinc.
class LivePlayer
{
public:
    void push(const std::byte* bytes, size_t size)
    {
        if (size < headerBytes + 2 * sizeof(float)) return;
        uint32_t rate = 0;
        std::memcpy(&rate, bytes, headerBytes);
        if (rate < 8000 || rate > 384000) return;
        if (sourceRate.exchange(rate) != rate) flush();
        const auto count = (size - headerBytes) / (2 * sizeof(float));
        const auto end = writeFrame.load();
        if (end + count - readFrame.load() >= capacity) return;
        for (size_t i = 0; i < count; ++i)
            std::memcpy(&data[(size_t) ((end + i) % capacity) * 2], bytes + headerBytes + i * 2 * sizeof(float), 2 * sizeof(float));
        writeFrame = end + count;
    }

    // Audio thread. Adds the incoming audio on top of what is already in the buffer.
    void mix(juce::AudioBuffer<float>& buffer, double hostRate)
    {
        const auto end = writeFrame.load();
        const double rate = sourceRate.load();
        if (flushRequested.exchange(false)) { position = flushTo; playing = false; readFrame = position; }
        if (hostRate <= 0.0 || rate <= 0.0) return;
        const auto cushion = (uint64_t) (rate * liveCushionSeconds);
        if (end - position > (uint64_t) (rate * liveMostSeconds)) position = end - cushion;
        if (!playing)
        {
            if (end - position < cushion) return;
            playing = true;
            for (auto& r : resampler) r.reset();
        }
        const int channels = juce::jmin(2, buffer.getNumChannels());
        const double ratio = rate / hostRate;
        const bool direct = std::abs(rate - hostRate) < 0.5;
        for (int done = 0; done < buffer.getNumSamples() && playing;)
        {
            const int wanted = juce::jmin(buffer.getNumSamples() - done, 512);
            const auto needed = direct ? (uint64_t) wanted : (uint64_t) std::ceil(wanted * ratio) + 2;
            if (end - position < needed || needed > scratchFrames) { playing = false; break; }
            for (int ch = 0; ch < 2; ++ch)
                for (uint64_t i = 0; i < needed; ++i) scratch[(size_t) ch][(size_t) i] = data[(size_t) ((position + i) % capacity) * 2 + (size_t) ch];
            int used = wanted;
            for (int ch = 0; ch < channels; ++ch)
            {
                if (direct) buffer.addFrom(ch, done, scratch[(size_t) ch].data(), wanted);
                else used = resampler[ch].processAdding(ratio, scratch[(size_t) ch].data(), buffer.getWritePointer(ch, done), wanted, 1.0f);
            }
            position += (uint64_t) used;
            done += wanted;
        }
        readFrame = position;
    }

    // Reading thread. After a change of reader, drops what piled up while nothing was reading.
    void catchUp()
    {
        const auto end = writeFrame.load();
        const auto cushion = (uint64_t) (sourceRate.load() * liveCushionSeconds);
        if (end > position + cushion) position = end - cushion;
        readFrame = position;
    }

    // Discards what has arrived so far, not what arrives after this call.
    void flush() { flushTo = writeFrame.load(); flushRequested = true; }

private:
    static constexpr uint64_t capacity = 1 << 20, scratchFrames = 1 << 15;
    std::vector<float> data = std::vector<float>((size_t) capacity * 2);
    std::array<std::vector<float>, 2> scratch {std::vector<float>((size_t) scratchFrames), std::vector<float>((size_t) scratchFrames)};
    juce::WindowedSincInterpolator resampler[2];
    std::atomic<uint64_t> writeFrame {0}, readFrame {0}, flushTo {0};
    std::atomic<uint32_t> sourceRate {0};
    std::atomic<bool> flushRequested {false};
    uint64_t position = 0; // audio thread only
    bool playing = false;
};

// Network thread. A short gap in the sequence is concealed by the codec; late and repeated packets are dropped.
class PreviewDecoder
{
public:
    explicit PreviewDecoder(Player& output) : player(output)
    {
        int error = 0;
        codec = opus_decoder_create(previewRate, 2, &error);
    }
    ~PreviewDecoder() { if (codec != nullptr) opus_decoder_destroy(codec); }

    void push(const std::byte* bytes, size_t size)
    {
        std::lock_guard<std::mutex> guard(lock);
        if (codec == nullptr || size <= headerBytes) return;
        uint32_t sequence = 0;
        std::memcpy(&sequence, bytes, headerBytes);
        if (started && sequence <= newest && newest - sequence < 1000) return;
        float frames[previewFrames * 2];
        if (started && sequence > newest)
            for (uint32_t missing = juce::jmin(sequence - newest - 1, 10u); missing > 0; --missing)
                player.push(frames, opus_decode_float(codec, nullptr, 0, frames, previewFrames, 0));
        newest = sequence;
        started = true;
        player.push(frames, opus_decode_float(codec, reinterpret_cast<const unsigned char*>(bytes) + headerBytes,
                                              (opus_int32) (size - headerBytes), frames, previewFrames, 0));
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
