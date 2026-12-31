// Drives two ShareProcessor instances through the same calls the editor makes: host, join, reply, send, receive.
#include "layout_audit.h"
#include "ChatPanel.h"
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

// Text from another computer: what counts as a link, what a page says about itself, and what is refused.
static void checkChatText()
{
    const auto found = chat::links(juce::String::fromUTF8("\xf0\x9f\x94\xa5 see (https://example.com/a_(b)?x=1&y=2), www.test.org. and youtu.be/jNQXAC9IVRw!"));
    CHECK(found.size() == 3);
    if (found.size() == 3)
    {
        CHECK(found[0].url == "https://example.com/a_(b)?x=1&y=2" && found[0].start == 7 && found[0].length == 33);
        CHECK(found[1].url == "https://www.test.org" && found[2].url == "https://youtu.be/jNQXAC9IVRw");
    }
    for (const auto* no : {"https://bank.com@evil.com/", "javascript:alert(1)", "file:///etc/passwd", "https://localhost/", "smb://a.b/c", "hello.there", "https://a.b/\"x", "https://b\xc3\xa4nk.com"})
        CHECK(chat::links(juce::String::fromUTF8(no)).empty());
    CHECK(chat::host("https://Example.com:8080/a?b") == "example.com" && chat::host("https://a.com?x=/b.com/") == "a.com");
    for (const auto* yes : {"https://www.youtube.com/watch?app=desktop&v=jNQXAC9IVRw&t=1m5s", "https://youtu.be/jNQXAC9IVRw?si=abc&t=65", "https://m.youtube.com/shorts/jNQXAC9IVRw?t=65s",
                            "https://music.youtube.com/watch?v=jNQXAC9IVRw&start=65", "https://youtube.com/live/jNQXAC9IVRw?t=65"})
    {
        const auto video = chat::youtube(yes);
        CHECK(video.id == "jNQXAC9IVRw" && video.start == 65);
    }
    for (const auto* no : {"https://youtube.com.evil.com/watch?v=jNQXAC9IVRw", "https://www.youtube.com/@jawed", "https://youtu.be/short", "https://youtu.be/jNQXAC9IVR%22", "https://notyoutube.com/watch?v=jNQXAC9IVRw"})
        CHECK(chat::youtube(no).id.isEmpty());
    CHECK(chat::clean(juce::String::fromUTF8("  a\xe2\x80\xae" "b\x07\r\nc  "), 100) == "ab\nc" && chat::clean("a\nb", 100, true) == "a b" && chat::clean("abcdef", 3) == "abc");
    CHECK(chat::isFlat("{\"a\":\"[{\\\"\",\"b\":1}") && ! chat::isFlat("{\"a\":[1]}") && ! chat::isFlat("{\"a\":{}}") && ! chat::isFlat("{\"a") && ! chat::isFlat("[]"));

    const auto page = chat::describe("<html><head><title>Plain</title><meta property='og:title' content='Kick &amp; Snare &#8211; it&#x27;s'><META content=\"/p.jpg\" name=\"og:image\"></head>");
    CHECK(page.title == juce::String::fromUTF8("Kick & Snare \xe2\x80\x93 it's") && page.image == "/p.jpg");
    CHECK(chat::describe("<title lang=en>\n Only a title </title>").title == "Only a title" && chat::describe("<meta property=og:title").title.isEmpty());

    juce::Image red(juce::Image::RGB, 1200, 800, true, juce::SoftwareImageType());
    red.clear(red.getBounds(), juce::Colours::red);
    juce::MemoryOutputStream png, jpeg;
    juce::PNGImageFormat().writeImageToStream(red, png);
    juce::JPEGImageFormat().writeImageToStream(red, jpeg);
    CHECK(chat::pictureSize(png.getMemoryBlock()) == juce::Point<int>(1200, 800) && chat::pictureSize(jpeg.getMemoryBlock()) == juce::Point<int>(1200, 800));
    CHECK(chat::picture(png.getMemoryBlock(), 1200 * 800).isValid() && ! chat::picture(png.getMemoryBlock(), 1200 * 800 - 1).isValid());
    const auto small = chat::unpack(chat::pack(chat::thumbnail(red)));
    CHECK(small.getWidth() == 480 && small.getHeight() == 270 && small.getPixelAt(240, 135).getRed() > 200 && small.getPixelAt(240, 135).getGreen() < 60);
    CHECK(! chat::unpack(juce::Base64::toBase64(jpeg.getData(), jpeg.getDataSize())).isValid() || 1200 * 800 <= 1024 * 1024);
    CHECK(! chat::unpack(juce::Base64::toBase64(png.getData(), png.getDataSize())).isValid() && ! chat::unpack("not base64").isValid());
    // A picture of noise compresses badly and must still stay below the limit, or be left out.
    juce::Image noise(juce::Image::RGB, 480, 270, true, juce::SoftwareImageType());
    juce::Random random(3);
    for (int y = 0; y < 270; ++y) for (int x = 0; x < 480; ++x) noise.setPixelAt(x, y, juce::Colour((juce::uint32) random.nextInt() | 0xff000000));
    CHECK(chat::pack(noise).length() <= (int) chat::largestPicture * 4 / 3 + 4);

    juce::StringArray asked;
    const auto web = [&](const juce::URL& address, size_t) -> juce::MemoryBlock
    {
        const auto url = address.toString(true);
        asked.add(url);
        const juce::String html = "<meta property=og:title content='A Page'><meta property=og:image content='/pic.png'>";
        if (url.contains("oembed")) return {"{\"title\":\"Me at the zoo\"}", 25};
        if (url.endsWith("jpg") || url.endsWith("png")) return png.getMemoryBlock();
        return {html.toRawUTF8(), html.getNumBytesAsUTF8()};
    };
    auto card = chat::lookUp("https://youtu.be/jNQXAC9IVRw", web);
    CHECK(card.title == "Me at the zoo" && card.image.isValid() && asked.size() == 2);
    asked.clear();
    card = chat::lookUp("https://example.com/post?id=a%20b&c=d", web);
    CHECK(card.title == "A Page" && card.image.isValid() && asked[0] == "https://example.com/post?id=a%20b&c=d" && asked[1] == "https://example.com/pic.png");
}

// Real sites and the real player, muted and off the screen: DAW_SHARE_CHECK_WEB=/path/to/name
static void checkWeb(const juce::String& path)
{
    ShareProcessor owner;
    const auto until = [](auto condition, int seconds)
    {
        for (int i = 0; i < seconds * 50 && ! condition(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        return condition();
    };
    for (const auto* url : {"https://www.youtube.com/watch?v=jNQXAC9IVRw", "https://en.wikipedia.org/wiki/Roland_TR-808", "https://github.com/juce-framework/JUCE"})
    {
        const auto card = owner.lookUpLink(url);
        std::cout << url << " -> \"" << card.title << "\" " << card.image.getWidth() << "x" << card.image.getHeight() << "\n";
        CHECK(card.title.isNotEmpty());
    }
    owner.showChat = true;
    owner.pairingFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("no_pairing_" + juce::Uuid().toString() + ".json");
    std::unique_ptr<juce::AudioProcessorEditor> editor(owner.createEditor());
    ChatPanel* found = nullptr;
    for (auto* child : editor->getChildren()) if (auto* chatPanel = dynamic_cast<ChatPanel*>(child)) found = chatPanel;
    CHECK(found != nullptr);
    if (found == nullptr) return;
    auto& panel = *found;
    panel.silent = true;
    editor->setTopLeftPosition(-3000, 100);
    editor->addToDesktop(0);
    editor->setVisible(true);
    CHECK(ChatPanel::canPlay());
    panel.play("https://youtu.be/jNQXAC9IVRw?t=3", "Me at the zoo");
    CHECK(until([&] { return panel.playing() != nullptr; }, 2));
    if (panel.playing() == nullptr) return;
    const auto ask = [&](const char* script)
    {
        double value = -1.0;
        bool answered = false;
        panel.playing()->evaluateJavascript(script, [&](const juce::WebBrowserComponent::EvaluationResult& r) { if (const auto* v = r.getResult()) value = (double) *v; answered = true; });
        until([&] { return answered; }, 5);
        return value;
    };
    const auto position = [&] { return ask("(function(){var v=document.querySelector('video');return v?v.currentTime:-1})()"); };
    CHECK(until([&] { return position() > 4.0; }, 25));
    std::cout << "video at " << position() << " s, player " << panel.playing()->getWidth() << "x" << panel.playing()->getHeight() << "\n";
    panel.cover(true);
    until([] { return false; }, 1);
    const double held = position();
    until([] { return false; }, 2);
    CHECK(held > 4.0 && std::abs(position() - held) < 0.05); // a request that covers the window stops the video
    panel.cover(false);
    until([] { return false; }, 1);
    CHECK(position() >= held && panel.playing()->isVisible()); // where it was, not from the start
    if (path != "1")
    {
        // The player is a system view that JUCE does not draw; its place is black here.
        juce::File file(path + "-player.png"); file.deleteFile();
        juce::FileOutputStream out(file);
        juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out);
    }
    panel.closeVideo();
    CHECK(panel.playing() == nullptr);
}

// Two people who have never connected reach each other by username. server/test_friends.py starts a server and passes the
// sessions for ann and Bob. Pictures: DAW_SHARE_SNAPSHOT_USERNAMES=/path/to/name
static void checkUsernames(const juce::StringArray& sessions, const juce::File& folder)
{
    const auto until = [](auto condition, int seconds)
    {
        for (int i = 0; i < seconds * 50 && !condition(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        return condition();
    };
    const auto press = [](juce::AudioProcessorEditor& editor, const juce::String& name)
    {
        for (auto* child : editor.getChildren())
            if (auto* button = dynamic_cast<juce::Button*>(child); button != nullptr && button->isVisible() && button->getButtonText() == name) { button->onClick(); return true; }
        return false;
    };
    const auto picture = [&](ShareProcessor& who, const char* name, const char* first = nullptr)
    {
        const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_USERNAMES", {});
        if (path.isEmpty()) return;
        std::unique_ptr<juce::AudioProcessorEditor> editor(who.createEditor());
        if (first != nullptr) CHECK(press(*editor, first));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
        juce::File file(path + "-" + name + ".png"); file.deleteFile();
        juce::FileOutputStream out(file);
        CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
    };
    ShareProcessor ann, bob;
    ann.pairingFile = folder.getChildFile("ann.json");
    bob.pairingFile = folder.getChildFile("bob.json");
    ann.windowShowing = bob.windowShowing = [] { return true; };
    bob.setMyName("Bobby");
    CHECK(!ann.snapshot().account.offered);
    CHECK(until([&] { return ann.snapshot().account.offered && bob.snapshot().account.offered; }, 12));
    picture(ann, "start");
    picture(ann, "signed-out", "Find by Username");
    ann.askUsername("Bob");
    CHECK(ann.snapshot().error == "Sign in first." && ann.snapshot().phase == ShareProcessor::Phase::idle);

    // The test plays the browser: it takes the sign-in address and comes back to the port named in it.
    const auto signIn = [&](ShareProcessor& who, const juce::String& name, const juce::String& session)
    {
        std::mutex lock;
        juce::String opened;
        who.account.openBrowser = [&](const juce::String& url) { std::lock_guard<std::mutex> guard(lock); opened = url; };
        who.account.signIn();
        CHECK(waitFor([&] { std::lock_guard<std::mutex> guard(lock); return opened.isNotEmpty(); }, 5));
        const juce::URL page(opened);
        const auto value = [&](const char* key) { return page.getParameterValues()[page.getParameterNames().indexOf(key)]; };
        const auto back = "http://127.0.0.1:" + value("port") + "/?session=" + session + "&username=" + name + "&state=";
        juce::URL(back + "wrong").readEntireTextStream();
        CHECK(!who.snapshot().account.signedIn); // only the sign-in that was started is accepted
        juce::URL(back + value("state")).readEntireTextStream();
        CHECK(waitFor([&] { return who.snapshot().account.signedIn && !who.snapshot().account.signingIn; }, 5));
        CHECK(who.snapshot().account.username == name);
    };
    signIn(ann, "ann", sessions[0]);
    signIn(bob, "Bob", sessions[1]);
    picture(ann, "signed-in", "Find by Username");
    for (const auto* no : {"", "two words", "../rooms"}) { ann.askUsername(no); CHECK(ann.snapshot().error == "Type their Puter username."); }
    ann.askUsername("ANN");
    CHECK(ann.snapshot().error == "That is your own username.");

    ann.askUsername("bob"); // declined
    if (const bool met = until([&] { return bob.snapshot().rung; }, 12); ! met) { CHECK(met); return; } // the rest depends on it
    CHECK(bob.snapshot().ringFrom == "ann" && bob.snapshot().ringByName && ann.snapshot().askingByName);
    picture(ann, "asking");
    picture(bob, "asked");
    bob.answerRing(false);
    CHECK(until([&] { return ann.snapshot().error == "bob cannot right now." && ann.snapshot().phase == ShareProcessor::Phase::idle; }, 12));
    CHECK(!bob.snapshot().rung);

    ann.askUsername("bob"); // withdrawn
    if (const bool met = until([&] { return bob.snapshot().rung; }, 12); ! met) { CHECK(met); return; } // the rest depends on it
    ann.endSession();
    CHECK(until([&] { return !bob.snapshot().rung; }, 12));

    ann.askUsername(" Bob "); // accepted
    if (const bool met = until([&] { return bob.snapshot().rung; }, 12); ! met) { CHECK(met); return; } // the rest depends on it
    bob.answerRing(true);
    if (const bool met = until([&] { return ann.snapshot().open && bob.snapshot().open; }, 30); ! met) { CHECK(met); return; } // the rest depends on it
    // They know each other now. ann gave no name, so bob sees the username.
    CHECK(until([&] { return ann.snapshot().people.size() == 1 && bob.snapshot().people.size() == 1; }, 5));
    CHECK(ann.snapshot().people[0].name == "Bobby" && bob.snapshot().people[0].name == "ann");
    ann.endSession();
    bob.endSession();
    ann.account.signOut();
    CHECK(!ann.snapshot().account.signedIn);
    CHECK(until([&] { return ann.snapshot().people[0].here; }, 12));
    ann.askToConnect(ann.snapshot().people[0].id); // from now on without an account
    if (const bool met = until([&] { return bob.snapshot().rung; }, 12); ! met) { CHECK(met); return; } // the rest depends on it
    CHECK(!bob.snapshot().ringByName);
    bob.answerRing(true);
    if (const bool met = until([&] { return ann.snapshot().open && bob.snapshot().open; }, 30); ! met) { CHECK(met); return; } // the rest depends on it
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    checkChatText();
    if (const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_CHECK_WEB", {}); path.isNotEmpty())
    {
        checkWeb(path);
        if (failures == 0) std::cout << "web OK\n";
        return failures == 0 ? 0 : 1;
    }
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("processor_test_" + juce::Uuid().toString());
    if (const auto sessions = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("DAW_SHARE_TEST_SESSIONS", {}), false); sessions.size() == 2)
    {
        checkUsernames(sessions, folder);
        folder.deleteRecursively();
        std::cout << (failures == 0 ? "username test passed\n" : "username test FAILED\n");
        return failures == 0 ? 0 : 1;
    }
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
    // Only the layout of every screen: DAW_SHARE_LAYOUT=/path/for/pictures
    if (const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_LAYOUT", {}); path.isNotEmpty())
    {
        host.prepareToPlay(48000.0, 480);
        return layout::audit(host, path) == 0 ? 0 : 1;
    }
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
    // Pictures of every screen, and nothing else: DAW_SHARE_SNAPSHOT_ALL=/path/to/name
    const auto screens = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_ALL", {});
    const auto screen = [&](ShareProcessor& side, const char* name, int width = 0, int height = 0, const char* press = nullptr)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(side.createEditor());
        if (width > 0) editor->setSize(width, height);
        juce::AudioBuffer<float> block(2, 480);
        juce::MidiBuffer midi;
        for (int i = 0; i < 60; ++i)
        {
            if (i == 20 && press != nullptr)
                for (auto* child : editor->getChildren())
                    if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->isVisible() && button->getButtonText() == press)
                        button->setState(juce::Button::buttonDown);
            for (auto* each : {&host, &guest}) { block.clear(); each->processBlock(block, midi); }
            juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        }
        juce::File file(screens + "-" + name + ".png"); file.deleteFile();
        juce::FileOutputStream out(file);
        CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
    };
    if (screens.isNotEmpty())
    {
        for (auto* side : {&host, &guest}) { side->prepareToPlay(48000.0, 480); side->lookUpLink = [](const juce::String&) { return chat::Card(); }; }
        screen(guest, "start");
    }
    const auto networkPath = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_NETWORK", {});
    if (networkPath.isNotEmpty()) smallest(guest, networkPath + "-start.png");
    host.startHost();
    CHECK(waitFor([&] { return host.snapshot().code.isNotEmpty(); }, 20));
    guest.startJoin(host.snapshot().code);
    CHECK(waitFor([&] { return guest.snapshot().code.isNotEmpty(); }, 20));
    host.applyReply(guest.snapshot().code);
    CHECK(waitFor([&] { return host.snapshot().open && guest.snapshot().open; }, 30));

    if (screens.isNotEmpty())
    {
        screen(host, "connected");
        screen(host, "smallest", 560, 420);
        screen(host, "pressed", 0, 0, "Go Live");
        screen(host, "pressed-group", 0, 0, "Send File\xe2\x80\xa6");
        CHECK(waitFor([&] { return host.snapshot().theyChat && guest.snapshot().theyChat; }, 5));
        guest.say("yo you there"); host.say("ok bet"); host.say("sending the stems now");
        CHECK(waitFor([&] { return host.messages().size() == 3 && guest.messages().size() == 3; }, 5));
        guest.say("say less, this one https://example.com/beat");
        host.startLive();
        CHECK(waitFor([&] { return guest.snapshot().liveOffered; }, 10));
        screen(guest, "offer");
        guest.respondToLive(true);
        host.showChat = true;
        screen(host, "live");
        host.askToPause();
        CHECK(waitFor([&] { return guest.snapshot().pauseAsked; }, 5));
        screen(guest, "pause");
        guest.agreeToPause();
        screen(guest, "listening", 560, 420);
        host.stopLive();
        CHECK(waitFor([&] { return ! host.snapshot().live; }, 5));
        host.startRecording();
        screen(host, "recording", 880, 420);
        // Every stage of saving the audio of a link, at the narrowest and in a wide window.
        host.linkAudio.staged = [](LinkAudio::Job& job)
        {
            using Stage = LinkAudio::Stage;
            const auto end = job.url.getLastCharacter();
            job.stage = end == '1' ? Stage::needsTool : end == '2' ? Stage::saving : end == '3' ? Stage::saved : end == '4' ? Stage::failed : Stage::none;
            job.size = 36400000; job.part = 0.42f; job.problem = "This one is private or needs an account.";
        };
        for (const auto* id : {"jNQXAC9IVRw", "jNQXAC9IVR1", "jNQXAC9IVR2", "jNQXAC9IVR3", "jNQXAC9IVR4"}) host.say("https://youtu.be/" + juce::String(id));
        screen(host, "links", 880, 1000);
        host.linkAudio.staged = nullptr;
        host.stopRecording();
        return failures == 0 ? 0 : 1;
    }

    // The conversation: text both ways, and a preview that only the sender looks up.
    {
        using Fate = chat::Message::Fate;
        std::atomic<int> hostLooked {0}, guestLooked {0};
        juce::Image picture(juce::Image::RGB, 480, 270, true, juce::SoftwareImageType());
        {
            juce::Graphics g(picture);
            g.setGradientFill({juce::Colours::orange, 0, 0, juce::Colours::purple, 480, 270, false});
            g.fillAll();
        }
        host.lookUpLink = [&](const juce::String& url) { ++hostLooked; return url == "https://youtu.be/jNQXAC9IVRw?t=5" ? chat::Card {"Me at the zoo", picture} : chat::Card(); };
        guest.lookUpLink = [&](const juce::String&) { ++guestLooked; return chat::Card(); };
        CHECK(waitFor([&] { return host.snapshot().theyChat && guest.snapshot().theyChat; }, 10));
        CHECK(! host.say("  \n ") && host.messages().empty());
        const juce::String words = juce::String::fromUTF8("yo \xf0\x9f\x94\xa5 \"check\" this\nhttps://youtu.be/jNQXAC9IVRw?t=5");
        CHECK(host.say(words));
        CHECK(waitFor([&] { const auto m = guest.messages(); return m.size() == 1 && m[0].card.image.isValid(); }, 10));
        CHECK(waitFor([&] { return host.messages()[0].fate == Fate::delivered && host.messages()[0].card.image.isValid(); }, 5));
        const auto got = guest.messages();
        CHECK(got[0].text == words && ! got[0].mine && got[0].card.title == "Me at the zoo" && got[0].card.image.getWidth() == 480);
        CHECK(guest.snapshot().chatUnread == 1 && ! guest.snapshot().chatLatest.containsChar('\n') && hostLooked == 1);
        CHECK(guest.say("that kick is crazy, run it back from the second verse"));
        CHECK(guest.say(juce::String::repeatedString(juce::String::fromUTF8("\xf0\x9f\x94\xa5"), 5000))); // the longest there is, cut to the limit
        CHECK(waitFor([&] { return host.messages().size() == 3; }, 10));
        CHECK(host.messages()[2].text.length() == chat::longest && guestLooked == 0);
        CHECK(host.say("look at https://example.com/@you") && waitFor([&] { return guest.messages().size() == 4; }, 5));
        CHECK(waitFor([&] { return hostLooked == 2; }, 5));
        guest.readChat();
        CHECK(guest.snapshot().chatUnread == 0);
        host.lookUpLink = guest.lookUpLink = [](const juce::String&) { return chat::Card(); }; // the counters end here
        if (const auto path = juce::SystemStats::getEnvironmentVariable("DAW_SHARE_SNAPSHOT_CHAT", {}); path.isNotEmpty())
        {
            const auto shoot = [&](ShareProcessor& side, const char* name, bool open, int width, int height)
            {
                side.showChat = open;
                std::unique_ptr<juce::AudioProcessorEditor> editor(side.createEditor());
                if (width > 0) editor->setSize(width, height);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(400);
                juce::File file(path + "-" + name + ".png"); file.deleteFile();
                juce::FileOutputStream out(file);
                CHECK(juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f), out));
                side.showChat = false;
            };
            host.say("ok bet"); host.say("sending the stems now");
            guest.say("say less. also https://en.wikipedia.org/wiki/Roland_TR-808 for the history");
            CHECK(waitFor([&] { return guest.messages().size() == 7 && host.messages().size() == 7; }, 5));
            shoot(guest, "unread", false, 0, 0);
            shoot(host, "host", true, 0, 0);
            shoot(guest, "guest", true, 0, 0);
            shoot(guest, "smallest", true, 880, 420);
            Rendezvous web; // the one picture that uses the network
            host.lookUpLink = [&](const juce::String& url) { return chat::lookUp(url, [&](const juce::URL& address, size_t limit) { return web.read(address, limit); }); };
            host.say("https://www.youtube.com/watch?v=jNQXAC9IVRw");
            CHECK(waitFor([&] { return guest.messages().back().card.image.isValid(); }, 20));
            shoot(guest, "youtube", true, 0, 0);
            host.lookUpLink = [](const juce::String&) { return chat::Card(); };
        }
    }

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
