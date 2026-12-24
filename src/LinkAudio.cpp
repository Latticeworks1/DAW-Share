#include "LinkAudio.h"

#include <opus.h>
#include <openssl/evp.h>

#if ! JUCE_WINDOWS
 #include <csignal>
 #include <fcntl.h>
 #include <poll.h>
 #include <spawn.h>
 #include <sys/wait.h>
 #include <unistd.h>
 #if JUCE_MAC
  #include <crt_externs.h>
static char** environment() { return *_NSGetEnviron(); } // a plugin cannot link to the variable itself
 #else
extern char** environ;
static char** environment() { return environ; }
 #endif
#endif

namespace
{
constexpr juce::int64 largestTool = 200 * 1024 * 1024;
constexpr int longestSeconds = 7200;

juce::File ownFolder()
{
    return juce::File::getSpecialLocation(
       #if JUCE_WINDOWS
        juce::File::windowsLocalAppData
       #else
        juce::File::userApplicationDataDirectory
       #endif
        ).getChildFile("DAW Share");
}

juce::String programName()
{
   #if JUCE_WINDOWS
    return "yt-dlp.exe";
   #else
    return "yt-dlp";
   #endif
}

// The name of the file that the makers of yt-dlp publish for this kind of computer.
juce::String publishedName()
{
   #if JUCE_WINDOWS
    return "yt-dlp.exe";
   #elif JUCE_MAC
    return "yt-dlp_macos";
   #else
    return "yt-dlp_linux";
   #endif
}

// Runs a program to its end and hands over what it writes, line by line. Returns its exit code, or -1 if it could not be
// started or was stopped. yt-dlp starts a second copy of itself, so on macOS everything it started is stopped with it.
int runProgram(const juce::StringArray& words, const std::function<bool()>& stop, const std::function<void(const juce::String&)>& heard)
{
    std::string line;
    const auto take = [&](const char* data, size_t count)
    {
        for (size_t i = 0; i < count; ++i)
        {
            if (data[i] != '\n' && data[i] != '\r') { if (line.size() < 8192) line += data[i]; continue; }
            if (! line.empty() && juce::CharPointer_UTF8::isValidString(line.data(), (int) line.size())) heard(juce::String::fromUTF8(line.data(), (int) line.size()));
            line.clear();
        }
    };
   #if JUCE_WINDOWS
    juce::ChildProcess program;
    if (! program.start(words)) return -1;
    std::atomic<bool> over {false}, killed {false};
    std::thread watch([&]
    {
        while (! over) { if (stop()) { killed = true; program.kill(); return; } juce::Thread::sleep(50); }
    });
    char byte;
    while (program.readProcessOutput(&byte, 1) == 1) take(&byte, 1);
    take("\n", 1);
    program.waitForProcessToFinish(5000);
    const int code = (int) program.getExitCode();
    over = true;
    watch.join();
    return killed ? -1 : code;
   #else
    int ends[2];
    if (pipe(ends) != 0) return -1;
    fcntl(ends[0], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&files, ends[1], STDERR_FILENO);
    posix_spawnattr_t how;
    posix_spawnattr_init(&how);
    short flags = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK;
   #if JUCE_MAC
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT; // the DAW's own files stay its own
   #endif
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setpgroup(&how, 0);
    posix_spawnattr_setflags(&how, flags);
    std::vector<std::string> text;
    for (const auto& word : words) text.push_back(word.toStdString());
    std::vector<char*> list;
    for (auto& word : text) list.push_back(word.data());
    list.push_back(nullptr);
    pid_t child = 0;
    const int failed = posix_spawn(&child, text[0].c_str(), &files, &how, list.data(), environment());
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    close(ends[1]);
    if (failed != 0) { close(ends[0]); return -1; }
    bool killed = false;
    for (;;)
    {
        if (stop()) { killed = true; ::kill(-child, SIGKILL); break; }
        pollfd waiting {ends[0], POLLIN, 0};
        if (poll(&waiting, 1, 100) <= 0) continue;
        char part[4096];
        const auto got = ::read(ends[0], part, sizeof(part));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        take(part, (size_t) got);
    }
    take("\n", 1);
    close(ends[0]);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return ! killed && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
   #endif
}

// Reads the Opus packets of a WebM file one after another. Containers are entered and everything else is passed over, so
// nothing is held in memory but the packet. The file comes from a stranger: every length is checked against what is left.
class WebmOpus
{
public:
    explicit WebmOpus(const juce::File& file) : in(file), total(in.getTotalLength()) {}

    int channels = 0, skip = 0; // known once next() has returned a packet
    bool usable() const { return in.openedOk() && total > 4; }

    bool next(std::vector<uint8_t>& packet)
    {
        while (in.getPosition() < total)
        {
            const auto id = number(false), size = number(true);
            const auto left = total - in.getPosition();
            if (id < 0) return false;
            switch (id)
            {
                case 0x18538067: case 0x1654ae6b: case 0xae: case 0x1f43b675: case 0xa0: continue; // Segment, Tracks, TrackEntry, Cluster, BlockGroup
                default: break;
            }
            if (size < 0 || size > left) return false;
            const auto end = in.getPosition() + size;
            if (id == 0x63a2 && size >= 19 && size < 1024) // CodecPrivate
            {
                uint8_t head[19];
                in.read(head, 19);
                if (std::memcmp(head, "OpusHead", 8) != 0 || head[9] < 1 || head[9] > 2 || head[18] != 0) return false;
                channels = head[9];
                skip = head[10] | head[11] << 8;
            }
            if ((id == 0xa3 || id == 0xa1) && channels > 0 && size > 4 && size < 65536) // SimpleBlock, Block
            {
                if (number(true) < 0) return false; // its track; the file has only one
                in.readShort();                     // its time
                const auto flags = (uint8_t) in.readByte();
                const auto rest = end - in.getPosition();
                if ((flags & 0x06) == 0 && rest > 0)
                {
                    packet.resize((size_t) rest);
                    if (in.read(packet.data(), (int) rest) != (int) rest) return false;
                    return true;
                }
            }
            if (! in.setPosition(end)) return false;
        }
        return false;
    }

private:
    // Its first byte says how long it is. An identifier keeps that mark; a size does not, and is -1 when left open.
    juce::int64 number(bool isSize)
    {
        const auto first = (uint8_t) in.readByte();
        int length = 1;
        while (length <= 8 && ! (first & (0x80 >> (length - 1)))) ++length;
        if (length > 8 || (! isSize && length > 4)) return -1;
        juce::int64 value = isSize ? first & (0xff >> length) : first;
        bool open = value == (0xff >> length);
        for (int i = 1; i < length; ++i)
        {
            const auto byte = (uint8_t) in.readByte();
            open = open && byte == 0xff;
            value = value << 8 | byte;
        }
        return isSize && open ? -1 : value;
    }
    juce::FileInputStream in;
    juce::int64 total;
};

std::unique_ptr<juce::AudioFormatWriter> wav(const juce::File& to, double rate, int channels)
{
    auto file = std::make_unique<juce::FileOutputStream>(to);
    if (! file->openedOk()) return {};
    std::unique_ptr<juce::OutputStream> stream(std::move(file));
    return juce::WavAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(channels).withBitsPerSample(24));
}

juce::String digestOf(const juce::File& file)
{
    juce::FileInputStream in(file);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (! in.openedOk() || context == nullptr || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1) return {};
    std::vector<char> part(1 << 16);
    for (int got; (got = in.read(part.data(), (int) part.size())) > 0;) EVP_DigestUpdate(context.get(), part.data(), (size_t) got);
    unsigned char sum[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    EVP_DigestFinal_ex(context.get(), sum, &length);
    return juce::String::toHexString(sum, (int) length, 0);
}

// What went wrong, in words for the person. yt-dlp's own line is kept when none of the usual causes is recognised.
juce::String explain(const juce::String& line)
{
    const auto has = [&](const char* words) { return line.containsIgnoreCase(words); };
    if (has("Unsupported URL")) return "There is no audio at this link.";
    if (has("Private video") || has("Sign in") || has("login") || has("cookies")) return "This one is private or needs an account.";
    if (has("unavailable") || has("removed") || has("404")) return "It is no longer there.";
    if (has("resolve") || has("timed out") || has("Connection refused") || has("unreachable")) return "The site could not be reached.";
    if (has("No space left")) return "The disk is full.";
    const auto rest = line.fromFirstOccurrenceOf("ERROR: ", false, false).fromLastOccurrenceOf("] ", false, false).trim();
    return rest.isEmpty() ? juce::String("yt-dlp stopped without saying why.") : "yt-dlp: " + rest.substring(0, 160);
}
}

LinkAudio::LinkAudio() = default;

LinkAudio::~LinkAudio()
{
    quitting = true;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (active != nullptr) active->cancel();
    }
    if (worker.joinable()) worker.join();
}

bool LinkAudio::suits(const juce::String& url)
{
    const auto rest = url.fromFirstOccurrenceOf("://", false, false);
    const auto site = rest.initialSectionNotContaining("/?#:").toLowerCase();
    const auto path = rest.initialSectionNotContaining("?#");
    if (! path.fromFirstOccurrenceOf("/", false, false).containsAnyOf("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")) return false;
    for (const auto* ending : {".wav", ".aif", ".aiff", ".flac", ".mp3", ".m4a", ".ogg", ".opus"}) if (path.endsWithIgnoreCase(ending)) return true;
    for (const auto* name : {"youtube.com", "youtu.be", "soundcloud.com", "bandcamp.com", "audiomack.com", "mixcloud.com", "vimeo.com", "tiktok.com", "instagram.com"})
        if (site == name || site.endsWith("." + juce::String(name))) return true;
    return false;
}

LinkAudio::Job LinkAudio::look(const juce::String& url) const
{
    Job found {url};
    {
        std::lock_guard<std::mutex> guard(lock);
        for (const auto& job : jobs) if (job.url == url) found = job;
    }
    if (staged) staged(found);
    return found;
}

void LinkAudio::change(const juce::String& url, const std::function<void(Job&)>& how, bool stageChanged)
{
    std::lock_guard<std::mutex> guard(lock);
    if (cancelled) return; // it was reset, and the same link may be waiting again
    for (auto& job : jobs) if (job.url == url) how(job);
    if (stageChanged) ++changes;
}

void LinkAudio::save(const juce::String& url, const juce::String& title)
{
    {
        std::lock_guard<std::mutex> guard(lock);
        auto found = std::find_if(jobs.begin(), jobs.end(), [&](const Job& job) { return job.url == url; });
        if (found == jobs.end()) found = jobs.insert(jobs.end(), Job {url});
        if (found->busy()) return;
        *found = Job {url, title, Stage::waiting};
        ++changes;
    }
    startWork();
}

void LinkAudio::getTool(const juce::String& url)
{
    juce::String title;
    {
        std::lock_guard<std::mutex> guard(lock);
        agreed.addIfNotAlreadyThere(url);
        for (const auto& job : jobs) if (job.url == url) title = job.title;
    }
    save(url, title);
}

void LinkAudio::cancel(const juce::String& url)
{
    std::lock_guard<std::mutex> guard(lock);
    if (current == url) { cancelled = true; if (active != nullptr) active->cancel(); }
    for (auto& job : jobs) if (job.url == url) { job = Job {url}; ++changes; }
}

bool LinkAudio::connect(juce::WebInputStream& stream, const std::function<void()>& connected)
{
    {
        std::lock_guard<std::mutex> guard(lock);
        if (stopped()) return false;
        active = &stream;
    }
    const bool good = stream.connect(nullptr) && stream.getStatusCode() == 200;
    if (good) connected();
    std::lock_guard<std::mutex> guard(lock);
    active = nullptr;
    return good;
}

void LinkAudio::startWork() // message thread
{
    {
        std::lock_guard<std::mutex> guard(lock);
        if (working) return;
        working = true;
    }
    if (worker.joinable()) worker.join(); // it has already said that it is finished
    worker = std::thread([this] { work(); });
}

void LinkAudio::work()
{
    for (;;)
    {
        Job next;
        bool mayFetch = false;
        {
            std::lock_guard<std::mutex> guard(lock);
            const auto found = std::find_if(jobs.begin(), jobs.end(), [](const Job& job) { return job.stage == Stage::waiting; });
            current = {};
            if (found == jobs.end() || quitting) { working = false; return; }
            next = *found;
            current = next.url;
            cancelled = false;
            mayFetch = agreed.contains(next.url);
            agreed.removeString(next.url);
        }
        run(next, mayFetch);
    }
}

juce::File LinkAudio::findTool() const
{
    if (tool != juce::File()) return tool;
    if (const auto own = ownFolder().getChildFile(programName()); own.existsAsFile()) return own;
    auto places = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("PATH", {}), juce::File::getSeparatorChar() == '\\' ? ";" : ":", "\"");
   #if ! JUCE_WINDOWS
    places.addArray({"/opt/homebrew/bin", "/usr/local/bin"}); // a DAW opened from the Dock is not told about these
   #endif
    for (const auto& place : places)
        if (juce::File::isAbsolutePath(place))
            if (const auto file = juce::File(place).getChildFile(programName()); file.existsAsFile()) return file;
    return {};
}

LinkAudio::Release LinkAudio::latest(juce::String& problem)
{
    Release found;
    juce::WebInputStream page(juce::URL("https://api.github.com/repos/yt-dlp/yt-dlp/releases/latest"), false);
    page.withConnectionTimeout(10000);
    connect(page, [&]
    {
        const auto reply = juce::JSON::parse(page.readEntireStreamAsString());
        if (const auto* assets = reply["assets"].getArray())
            for (const auto& asset : *assets)
                if (asset["name"].toString() == publishedName())
                    found = {asset["browser_download_url"].toString(), asset["digest"].toString(), (juce::int64) asset["size"]};
    });
    const bool good = found.url.startsWith("https://github.com/yt-dlp/yt-dlp/releases/download/") && found.digest.startsWith("sha256:")
                   && found.digest.length() == 71 && found.size > 0 && found.size <= largestTool;
    if (! good) { problem = "yt-dlp could not be found on GitHub. Try again in a while."; return {}; }
    return found;
}

juce::File LinkAudio::fetchTool(const juce::String& url, const Release& from, juce::String& problem)
{
    const auto place = ownFolder().getChildFile(programName());
    const juce::TemporaryFile part(place);
    if (const auto made = ownFolder().createDirectory(); made.failed()) { problem = made.getErrorMessage(); return {}; }
    {
        juce::WebInputStream in(juce::URL::createWithoutParsing(from.url), false);
        in.withConnectionTimeout(15000).withNumRedirectsToFollow(5);
        juce::FileOutputStream out(part.getFile());
        if (! out.openedOk()) { problem = "The disk is full or cannot be written to."; return {}; }
        const bool reached = connect(in, [&]
        {
            std::vector<char> data(1 << 16);
            juce::int64 done = 0;
            while (! stopped() && done <= from.size)
            {
                const int got = in.read(data.data(), (int) data.size());
                if (got <= 0) break;
                if (! out.write(data.data(), (size_t) got)) { problem = "The disk is full."; return; }
                done += got;
                change(url, [&](Job& job) { job.part = (float) ((double) done / (double) from.size); }, false);
            }
        });
        if (! reached) problem = "yt-dlp could not be downloaded.";
        if (problem.isNotEmpty()) return {};
    }
    if (stopped()) return {};
    if (digestOf(part.getFile()) != from.digest.substring(7).toLowerCase()) { problem = "The download of yt-dlp arrived damaged and was thrown away."; return {}; }
    part.getFile().setExecutePermission(true);
    if (! part.overwriteTargetFileWithTemporary()) { problem = "yt-dlp could not be put in place."; return {}; }
    return place;
}

void LinkAudio::run(Job job, bool mayFetch)
{
    const auto url = job.url;
    const auto step = [&](Stage stage) { change(url, [&](Job& j) { j.stage = stage; j.part = -1.0f; }); };
    const auto fail = [&](const juce::String& why) { change(url, [&](Job& j) { j.stage = Stage::failed; j.problem = why; }); };
    juce::String problem;

    step(Stage::looking);
    auto program = findTool();
    if (program == juce::File())
    {
        if (release.url.isEmpty()) release = latest(problem);
        if (release.url.isEmpty()) return fail(problem);
        if (! mayFetch)
        {
            change(url, [&](Job& j) { j.stage = Stage::needsTool; j.size = release.size; });
            return;
        }
        step(Stage::fetchingTool);
        program = fetchTool(url, release, problem);
        if (program == juce::File()) return fail(problem);
    }
    // Sites change and old copies stop working, so the copy that belongs to this program brings itself up to date.
    else if (program.getParentDirectory() == ownFolder() && juce::Time::getCurrentTime() - program.getLastModificationTime() > juce::RelativeTime::days(7))
    {
        runProgram({program.getFullPathName(), "--ignore-config", "-U"}, [this] { return stopped(); }, [](const juce::String&) {});
        program.setLastModificationTime(juce::Time::getCurrentTime());
    }
    if (stopped()) return;

    step(Stage::saving);
    const auto place = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("daw-share-" + juce::Uuid().toString());
    if (place.createDirectory().failed()) return fail("The disk is full or cannot be written to.");
    const juce::ScopeGuard cleanUp {[&] { place.deleteRecursively(); }};
    juce::String title, complaint;
    bool passedOver = false;
    const int code = runProgram({program.getFullPathName(), "--ignore-config", "--no-plugin-dirs", "--no-playlist", "--no-cache-dir", "--no-warnings", "--no-mtime",
                                 "--newline", "--progress", "--no-simulate", "--no-quiet", "--socket-timeout", "15", "--retries", "3", "--max-filesize", "2G",
                                 "--match-filter", "!is_live&duration<?" + juce::String(longestSeconds),
                                 "-f", "bestaudio[acodec=opus][ext=webm]/bestaudio/best",
                                 "--progress-template", "download:DAWSHARE|%(progress.downloaded_bytes)s|%(progress.total_bytes)s|%(progress.total_bytes_estimate)s",
                                 "--print", "before_dl:DAWTITLE|%(title)j",
                                 "-P", place.getFullPathName(), "-o", "audio.%(ext)s", "--", url},
        [this] { return stopped(); },
        [&](const juce::String& line)
        {
            if (line.startsWith("DAWSHARE|"))
            {
                const auto parts = juce::StringArray::fromTokens(line, "|", "");
                const double all = juce::jmax(parts[2].getDoubleValue(), parts[3].getDoubleValue());
                if (all > 0) change(url, [&](Job& j) { j.part = (float) juce::jlimit(0.0, 1.0, parts[1].getDoubleValue() / all); }, false);
            }
            else if (line.startsWith("DAWTITLE|")) title = juce::JSON::fromString(line.fromFirstOccurrenceOf("|", false, false)).toString();
            else if (line.contains("ERROR: ")) complaint = line;
            else if (line.contains("does not pass filter")) passedOver = true;
        });
    if (stopped()) return;
    if (passedOver) return fail("It is a live stream or longer than two hours.");
    const auto files = place.findChildFiles(juce::File::findFiles, false, "audio.*");
    if (code != 0 || files.isEmpty() || files[0].hasFileExtension("part"))
        return fail(code == -1 ? juce::String("yt-dlp could not be started. This DAW may not let plugins start other programs.") : explain(complaint));

    step(Stage::converting);
    if (title.isEmpty()) title = job.title;
    auto name = juce::File::createLegalFileName(title).removeCharacters("\r\n\t").trim().trimCharactersAtStart(".").substring(0, 80).trim();
    if (name.isEmpty()) name = "Audio from a link";
    if (const auto made = folder.createDirectory(); made.failed()) return fail(made.getErrorMessage());
    auto result = files[0].hasFileExtension("wav") ? files[0] : toWav(files[0], place.getChildFile("result.wav"), cancelled, problem);
    if (stopped()) return;
    if (problem.isNotEmpty()) return fail(problem);
    if (result == juce::File()) result = files[0]; // no decoder here: the DAW may have one
    const auto target = folder.getNonexistentChildFile(name, result.getFileExtension(), true);
    if (! result.moveFileTo(target)) return fail("The file could not be put in " + folder.getFullPathName() + ".");
    if (stopped()) { target.deleteFile(); return; }
    change(url, [&](Job& j) { j.stage = Stage::saved; j.file = target; });
    if (onSaved) onSaved(target);
}

juce::File LinkAudio::toWav(const juce::File& from, const juce::File& to, const std::atomic<bool>& stop, juce::String& problem)
{
    if (from.hasFileExtension("webm"))
    {
        WebmOpus packets(from);
        std::vector<uint8_t> packet;
        if (! packets.usable() || ! packets.next(packet)) { problem = "The audio could not be read."; return {}; }
        int error = 0;
        const std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder(opus_decoder_create(48000, packets.channels, &error), opus_decoder_destroy);
        const auto writer = wav(to, 48000.0, packets.channels);
        if (decoder == nullptr || writer == nullptr) { problem = "The disk is full or cannot be written to."; return {}; }
        constexpr int longestPacket = 5760;
        std::vector<float> mixed((size_t) (longestPacket * packets.channels));
        juce::AudioBuffer<float> parted(packets.channels, longestPacket);
        int skip = packets.skip;
        do
        {
            if (stop) return {};
            const int got = opus_decode_float(decoder.get(), packet.data(), (opus_int32) packet.size(), mixed.data(), longestPacket, 0);
            if (got <= 0) continue; // one damaged packet
            for (int c = 0; c < packets.channels; ++c)
                for (int i = 0; i < got; ++i) parted.setSample(c, i, juce::jlimit(-1.0f, 1.0f, mixed[(size_t) (i * packets.channels + c)]));
            const int unheard = juce::jmin(skip, got); // the decoder's run-in
            skip -= unheard;
            if (got > unheard && ! writer->writeFromAudioSampleBuffer(parted, unheard, got - unheard)) { problem = "The disk is full."; return {}; }
        } while (packets.next(packet));
        return to;
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(from));
    if (reader == nullptr || reader->numChannels == 0 || reader->lengthInSamples <= 0) return {};
    const auto writer = wav(to, reader->sampleRate, (int) juce::jmin(2u, reader->numChannels));
    if (writer == nullptr) { problem = "The disk is full or cannot be written to."; return {}; }
    constexpr int block = 1 << 16;
    for (juce::int64 at = 0; at < reader->lengthInSamples; at += block)
    {
        if (stop) return {};
        if (! writer->writeFromAudioReader(*reader, at, (int) juce::jmin((juce::int64) block, reader->lengthInSamples - at))) { problem = "The disk is full."; return {}; }
    }
    return to;
}
