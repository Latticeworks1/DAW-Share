#include "ChatPanel.h"
#include "Style.h"

using namespace style;

namespace
{
constexpr int inset = 16, outside = 10, playerSmallest = 200; // YouTube asks for at least 200 by 200

juce::WebBrowserComponent::Options webOptions()
{
    using Options = juce::WebBrowserComponent::Options;
    auto options = Options().withKeepPageLoadedWhenBrowserIsHidden(); // hiding pauses it, and it goes on from the same place
   #if JUCE_WINDOWS
    options = options.withBackend(Options::Backend::webview2)
        .withWinWebView2Options(Options::WinWebView2().withStatusBarDisabled().withBackgroundColour(juce::Colours::black)
            // The default place is beside the DAW's program, where a plugin may not write.
            .withUserDataFolder(juce::File::getSpecialLocation(juce::File::windowsLocalAppData).getChildFile("DAW Share").getChildFile("WebView2")));
   #endif
    return options;
}
}

class ChatPanel::Player final : public juce::WebBrowserComponent
{
public:
    Player() : WebBrowserComponent(webOptions()) { setTitle("YouTube video"); }

    void load(const chat::Video& video, bool quiet)
    {
        // YouTube plays only for programs that say who they are, in this header and in this form.
        const juce::StringArray identity {"Referer: https://audio.local.daw-share"};
        goToURL("https://www.youtube.com/embed/" + video.id + "?autoplay=1&playsinline=1&rel=0&fs=0&start=" + juce::String(video.start)
                    + (quiet ? "&mute=1" : ""), &identity);
        // JUCE loads the last address again the first time the view is shown after being hidden, which would start the
        // video over. This makes it forget the address, and does nothing else on a page that has none after it.
        goForward();
    }

    void pause() { evaluateJavascript("document.querySelectorAll('video').forEach(function (v) { v.pause(); })"); }

    // Links in the player lead to the browser; the player itself never becomes a place to browse.
    bool pageAboutToLoad(const juce::String& url) override
    {
        if (url.startsWith("https://www.youtube.com/watch")) { newWindowAttemptingToLoad(url); return false; }
        return url.startsWith("https://") || url.startsWith("about:") || url.startsWith("blob:");
    }
    void newWindowAttemptingToLoad(const juce::String& url) override
    {
        if (chat::isWebAddress(url)) juce::URL::createWithoutParsing(url).launchInDefaultBrowser();
    }
};

// One message: its text, and under it the preview of its first link.
class ChatPanel::Bubble final : public juce::Component
{
public:
    Bubble(ChatPanel& owner, const chat::Message& m, bool last) : panel(owner), message(m)
    {
        links = chat::links(message.text);
        const bool onlyLink = links.size() == 1 && links[0].length == (int) message.text.length();
        ink = message.mine ? onFill : text;
        if (! onlyLink) said = styled(message.text);
        if (! links.empty())
        {
            url = links[0].url;
            video = chat::youtube(url).id.isNotEmpty();
            title = message.card.title.isNotEmpty() ? message.card.title : url.fromFirstOccurrenceOf("://", false, false);
            const bool plays = video && ChatPanel::canPlay();
            openButton.setButtonText(plays ? "Play" : "Open");
            openButton.setTitle((plays ? "Play " : "Open ") + title);
            style::colour(openButton, style::control);
            openButton.onClick = [this, plays] { if (plays) panel.play(url, title); else panel.open(url); };
            addAndMakeVisible(openButton);
            showJob();
            if (LinkAudio::suits(url) || job.stage != LinkAudio::Stage::none)
            {
                saveButton.onClick = [this] { saveOrCancel(); };
                addAndMakeVisible(saveButton);
            }
        }
        if (message.mine)
        {
            using Fate = chat::Message::Fate;
            if (message.fate == Fate::failed)
            {
                state = "Not delivered";
                again.setButtonText("Send Again");
                style::colour(again, juce::Colours::transparentBlack, style::link);
                again.onClick = [this] { panel.share.sayAgain(message.number); };
                addAndMakeVisible(again);
            }
            else if (last) state = message.fate == Fate::delivered ? "Delivered" : "Sending";
        }
        setTitle((message.mine ? "You: " : "They: ") + message.text);
    }

    int layOut(int width)
    {
        const int most = juce::jmin(360, width * 86 / 100);
        int y = 0;
        textArea = cardArea = {};
        if (said.getText().isNotEmpty())
        {
            layout.createLayout(said, (float) (most - 24));
            float used = 0;
            for (const auto& line : layout) used = juce::jmax(used, line.getLineBoundsX().getEnd());
            textArea = {0, 0, juce::jmin(most, (int) std::ceil(used) + 24), (int) std::ceil(layout.getHeight()) + 14};
            y = textArea.getBottom();
        }
        if (url.isNotEmpty())
        {
            const int cardWidth = juce::jmin(280, most);
            if (y > 0) y += 4;
            const int pictureHeight = message.card.image.isValid() ? cardWidth * 9 / 16 : 0;
            name.createLayout([&]
            {
                juce::AttributedString s(title);
                s.setFont(face(13.0f, true));
                s.setColour(text);
                s.setWordWrap(juce::AttributedString::byChar);
                return s;
            }(), (float) (cardWidth - 20));
            const int titleHeight = juce::jmin(36, (int) std::ceil(name.getHeight()));
            cardArea = {0, y, cardWidth, pictureHeight + 10 + titleHeight + 10 + 24 + 10};
            pictureArea = cardArea.withHeight(pictureHeight);
            titleArea = {10, y + pictureHeight + 10, cardWidth - 20, titleHeight};
            hostArea = {10, titleArea.getBottom() + 10, cardWidth - 20, 24};
            if (saveButton.isVisible())
            {
                // Two buttons and the site do not fit in one row, so the site stands under the title.
                hostArea = {10, titleArea.getBottom() + 2, cardWidth - 20, 16};
                noteArea = hostArea.translated(0, 16 + 4).withHeight(0);
                if (const auto words = note(); words.isNotEmpty())
                {
                    juce::AttributedString s(words);
                    s.setFont(face(11.0f));
                    s.setColour(job.stage == LinkAudio::Stage::failed ? danger : text);
                    s.setWordWrap(juce::AttributedString::byWord);
                    noted.createLayout(s, (float) noteArea.getWidth());
                    noteArea.setHeight((int) std::ceil(noted.getHeight()));
                }
                buttonArea = {10, noteArea.getBottom() + (noteArea.isEmpty() ? 6 : 10), cardWidth - 20, 28};
                cardArea.setBottom(buttonArea.getBottom() + 10);
            }
            y = cardArea.getBottom();
        }
        if (message.mine)
        {
            textArea.setX(width - textArea.getWidth());
            const int shift = width - cardArea.getWidth();
            for (auto* area : {&cardArea, &pictureArea, &titleArea, &hostArea, &noteArea, &buttonArea}) area->translate(shift, 0);
        }
        if (saveButton.isVisible())
        {
            constexpr int inside = (int) glass::swell;
            auto row = buttonArea.expanded(inside);
            openButton.setBounds(row.removeFromLeft(64 + 2 * inside));
            row.removeFromLeft(8 - 2 * inside);
            saveButton.setBounds(row.removeFromLeft(100 + 2 * inside));
        }
        else if (url.isNotEmpty()) openButton.setBounds(hostArea.removeFromRight(68).expanded(0, 2));
        if (state.isNotEmpty())
        {
            stateArea = {0, y + 2, width, 20};
            if (again.isVisible()) again.setBounds(stateArea.removeFromRight(84));
            y = stateArea.getBottom();
        }
        setSize(width, y);
        return y;
    }

    void paint(juce::Graphics& g) override
    {
        if (! textArea.isEmpty())
        {
            g.setColour(message.mine ? accent : juce::Colour(0x18ffffff));
            g.fillRoundedRectangle(textArea.toFloat(), juce::jmin(card, (float) textArea.getHeight() / 2));
            layout.draw(g, textArea.toFloat().reduced(12.0f, 7.0f).withWidth((float) textArea.getWidth()));
        }
        if (! cardArea.isEmpty())
        {
            juce::Path shape;
            shape.addRoundedRectangle(cardArea.toFloat().reduced(0.5f), card);
            g.setColour(control);
            g.fillPath(shape);
            if (! pictureArea.isEmpty())
            {
                juce::Graphics::ScopedSaveState saved(g);
                g.reduceClipRegion(shape);
                g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
                g.drawImage(message.card.image, pictureArea.toFloat(), juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination);
            }
            {
                juce::Graphics::ScopedSaveState saved(g);
                g.reduceClipRegion(titleArea);
                name.draw(g, titleArea.toFloat().withHeight(1000.0f));
            }
            g.setColour(muted);
            g.setFont(face(11.0f));
            g.drawText(chat::host(url), hostArea.withTrimmedRight(8), juce::Justification::centredLeft, true); // where it really leads
            if (! noteArea.isEmpty()) noted.draw(g, noteArea.toFloat());
            g.setColour(hairline);
            g.strokePath(shape, juce::PathStrokeType(1.0f));
        }
        if (state.isNotEmpty())
        {
            g.setColour(message.fate == chat::Message::Fate::failed ? danger : muted);
            g.setFont(face(11.0f));
            g.drawText(state, stateArea, juce::Justification::centredRight);
        }
    }

    void mouseMove(const juce::MouseEvent& event) override
    {
        setMouseCursor(linkAt(event.position).isNotEmpty() || pictureArea.contains(event.getPosition()) ? juce::MouseCursor::PointingHandCursor
                                                                                                        : juce::MouseCursor::NormalCursor);
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        if (event.mouseWasDraggedSinceMouseDown()) return;
        const auto target = linkAt(event.position);
        if (event.mods.isPopupMenu()) { showMenu(target.isNotEmpty() || ! cardArea.contains(event.getPosition()) ? target : url); return; }
        if (target.isNotEmpty()) panel.open(target);
        else if (pictureArea.contains(event.getPosition())) openButton.triggerClick();
    }

    // How far saving has come. Only this changes many times a second, so the conversation is not laid out again for it.
    void tick() { if (saveButton.isVisible() && job.busy()) showJob(); }

private:
    void saveOrCancel()
    {
        using Stage = LinkAudio::Stage;
        auto& audio = panel.share.linkAudio;
        if (job.stage == Stage::saved && job.file.existsAsFile()) job.file.revealToUser();
        else if (job.stage == Stage::needsTool) audio.getTool(url);
        else if (job.busy()) audio.cancel(url);
        else audio.save(url, title);
    }

    void showJob()
    {
        using Stage = LinkAudio::Stage;
        job = panel.share.linkAudio.look(url);
        const auto percent = job.part < 0 ? juce::String() : " " + juce::String(juce::roundToInt(job.part * 100.0f)) + "%";
        saveButton.setButtonText(job.busy() ? "Cancel" + percent : job.stage == Stage::needsTool ? "Get yt-dlp"
                                 : job.stage == Stage::failed ? "Try Again" : job.stage == Stage::saved ? "Show File" : "Save Audio");
        saveButton.setTitle(saveButton.getButtonText() + ": " + title);
        style::colour(saveButton, style::control);
    }

    juce::String note() const
    {
        using Stage = LinkAudio::Stage;
        switch (job.stage)
        {
            case Stage::waiting: return "Waiting for the one before it.";
            case Stage::looking: return juce::String::fromUTF8("Getting ready\xe2\x80\xa6");
            case Stage::needsTool: return "This needs yt-dlp, a separate free program: " + juce::String(juce::jmax(1, juce::roundToInt((double) job.size / 1.0e6))) + " MB from github.com/yt-dlp.";
            case Stage::fetchingTool: return juce::String::fromUTF8("Getting yt-dlp\xe2\x80\xa6");
            case Stage::saving: return juce::String::fromUTF8("Saving the audio\xe2\x80\xa6");
            case Stage::converting: return juce::String::fromUTF8("Making a WAV\xe2\x80\xa6");
            case Stage::saved: return "Saved. Drag it from the window onto a track.";
            case Stage::failed: return "Not saved. " + job.problem;
            case Stage::none: break;
        }
        return {};
    }

    juce::AttributedString styled(const juce::String& words) const
    {
        juce::AttributedString s;
        s.setWordWrap(juce::AttributedString::byWord);
        s.setLineSpacing(1.0f);
        int at = 0;
        const auto font = face(13.0f);
        for (const auto& l : links)
        {
            s.append(words.substring(at, l.start), font, ink);
            auto underlined = font;
            underlined.setUnderline(true);
            s.append(words.substring(l.start, l.start + l.length), underlined, message.mine ? onFill : style::link);
            at = l.start + l.length;
        }
        s.append(words.substring(at), font, ink);
        return s;
    }

    juce::String linkAt(juce::Point<float> where) const
    {
        const auto origin = textArea.toFloat().reduced(12.0f, 7.0f).getPosition();
        if (textArea.isEmpty()) return {};
        for (const auto& line : layout)
            for (const auto* run : line.runs)
                for (const auto& l : links)
                {
                    if (run->stringRange.getStart() < l.start || run->stringRange.getStart() >= l.start + l.length || run->glyphs.isEmpty()) continue;
                    const auto& first = run->glyphs.getReference(0);
                    const auto& last = run->glyphs.getReference(run->glyphs.size() - 1);
                    const auto start = origin + line.lineOrigin + first.anchor;
                    const juce::Rectangle<float> area(start.x, start.y - line.ascent, last.anchor.x + last.width - first.anchor.x, line.ascent + line.descent);
                    if (area.contains(where)) return l.url;
                }
        return {};
    }

    void showMenu(const juce::String& target)
    {
        juce::PopupMenu menu;
        menu.setLookAndFeel(&getLookAndFeel());
        menu.addItem("Copy Message", [words = message.text] { juce::SystemClipboard::copyTextToClipboard(words); });
        if (target.isNotEmpty())
        {
            menu.addItem("Copy Link", [target] { juce::SystemClipboard::copyTextToClipboard(target); });
            menu.addItem("Save Audio", ! panel.share.linkAudio.look(target).busy(), false,
                         [safe = juce::Component::SafePointer<ChatPanel>(&panel), target] { if (safe != nullptr) safe->share.linkAudio.save(target, {}); });
            menu.addItem("Open Link in Browser", [target] { juce::URL::createWithoutParsing(target).launchInDefaultBrowser(); });
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition());
    }

    ChatPanel& panel;
    const chat::Message message;
    std::vector<chat::Link> links;
    juce::AttributedString said;
    juce::TextLayout layout, name, noted;
    juce::Colour ink;
    juce::String url, title, state;
    bool video = false;
    juce::Rectangle<int> textArea, cardArea, pictureArea, titleArea, hostArea, noteArea, buttonArea, stateArea;
    LinkAudio::Job job;
    glass::Button openButton, saveButton, again;
};

bool ChatPanel::canPlay()
{
    static const bool available = juce::WebBrowserComponent::areOptionsSupported(webOptions());
    return available;
}

ChatPanel::ChatPanel(ShareProcessor& owner) : share(owner)
{
    setTitle("Chat");
    for (auto* label : {&heading, &empty, &videoTitle})
    {
        addAndMakeVisible(*label);
        label->setBorderSize({});
        label->setMinimumHorizontalScale(1.0f);
        label->setInterceptsMouseClicks(false, false);
    }
    heading.setText("Chat", juce::dontSendNotification);
    heading.setFont(face(15.0f, true));
    heading.setColour(juce::Label::textColourId, text);
    empty.setText("Messages, links and YouTube videos that you send each other appear here. They are gone when you quit.", juce::dontSendNotification);
    empty.setFont(face(12.0f));
    empty.setColour(juce::Label::textColourId, muted);
    empty.setJustificationType(juce::Justification::centred);
    videoTitle.setFont(face(12.0f, true));
    videoTitle.setColour(juce::Label::textColourId, text);
    addAndMakeVisible(viewport);
    viewport.setViewedComponent(&list, false);
    viewport.setScrollBarsShown(true, false);
    viewport.setScrollBarThickness(8);
    viewport.getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, juce::Colour(0x60ffffff));
    addAndMakeVisible(entry);
    entry.setTitle("Message");
    entry.setMultiLine(true, true);
    entry.setReturnKeyStartsNewLine(false);
    entry.setFont(face(13.0f));
    entry.setIndents(12, 8);
    entry.setBorder({1, 1, 1, controlHeight}); // the send button sits inside the field
    entry.setScrollBarThickness(8);
    entry.setInputRestrictions(chat::longest);
    entry.setColour(juce::TextEditor::textColourId, text);
    entry.onReturnKey = [this] { send(); };
    entry.onTextChange = [this] { sendButton.setEnabled(entry.isEnabled() && entry.getText().trim().isNotEmpty()); resized(); };
    addAndMakeVisible(sendButton);
    prominent(sendButton, true);
    sendButton.getProperties().set("arrow", true);
    sendButton.setTitle("Send");
    sendButton.setEnabled(false);
    sendButton.onClick = [this] { send(); write(); };
    for (auto* button : {&closeButton, &browserButton}) { addChildComponent(*button); style::colour(*button, style::control); }
    closeButton.onClick = [this] { closeVideo(); };
    browserButton.onClick = [this] { if (player) player->pause(); juce::URL::createWithoutParsing(videoLink).launchInDefaultBrowser(); };
}

ChatPanel::~ChatPanel() = default;

juce::WebBrowserComponent* ChatPanel::playing() const { return player.get(); }

void ChatPanel::paint(juce::Graphics& g)
{
    paintBehind(g);
    if (player) { g.setColour(juce::Colours::black); g.fillRect(player->getBounds()); }
}

// A card of its own, the same distance from the window's edges all round. Dark enough to read on whatever is behind it.
void ChatPanel::paintBehind(juce::Graphics& g)
{
    const auto area = getLocalBounds().withTrimmedLeft(outside / 2).reduced(outside / 2, outside).withTrimmedRight(outside / 2).toFloat();
    glass::pane(g, *this, area, 20.0f, juce::Colour(0x0fffffff));
}

void ChatPanel::resized()
{
    const bool toEnd = atEnd();
    auto area = getLocalBounds().withTrimmedLeft(outside / 2).reduced(outside / 2, outside).withTrimmedRight(outside / 2).reduced(inset);
    heading.setBounds(area.removeFromTop(24));
    area.removeFromTop(8);
    // As tall as what is written, up to four lines. The text editor's own height includes its empty space.
    const auto written = entry.getText();
    juce::AttributedString words(written + (written.endsWithChar('\n') || written.isEmpty() ? " " : ""));
    words.setFont(entry.getFont());
    juce::TextLayout wrapped;
    wrapped.createLayout(words, (float) (area.getWidth() - controlHeight - 32));
    auto bottom = area.removeFromBottom(controlHeight + 17 * (juce::jlimit(1, 4, wrapped.getNumLines()) - 1));
    entry.setBounds(bottom);
    sendButton.setBounds(bottom.removeFromRight(controlHeight).removeFromBottom(controlHeight).reduced(1));
    area.removeFromBottom(8);
    if (player)
    {
        // The messages keep some room in a low window; the video is letterboxed when it is given less than it wants.
        const int wanted = juce::jmax(playerSmallest, area.getWidth() * 9 / 16);
        player->setBounds(area.removeFromTop(juce::jmax(playerSmallest, juce::jmin(wanted, area.getHeight() - 150))));
        area.removeFromTop(6);
        videoTitle.setBounds(area.removeFromTop(18));
        area.removeFromTop(4);
        auto row = area.removeFromTop(32);
        closeButton.setBounds(row.removeFromLeft(112));
        row.removeFromLeft(gap - 4);
        browserButton.setBounds(row.removeFromLeft(148));
        area.removeFromTop(8);
    }
    viewport.setBounds(area);
    empty.setBounds(area.reduced(12, 0));
    if (area != shownArea) { shownArea = area; rebuild(toEnd); }
}

void ChatPanel::update(const ShareProcessor::SessionState& s)
{
    const bool can = s.open && s.theyChat;
    const juce::String hint = can ? "Message or link" : ! s.open ? "Connect to send messages"
                            : s.chatUnknown ? "Connecting the chat" : "They need to update to chat";
    if (hint != entry.getTextToShowWhenEmpty()) { entry.setTextToShowWhenEmpty(hint, muted); entry.repaint(); }
    if (entry.isEnabled() != can)
    {
        entry.setEnabled(can);
        sendButton.setEnabled(can && entry.getText().trim().isNotEmpty());
    }
    const int saving = share.linkAudio.version();
    if (s.chatVersion != shownVersion || saving != shownSaving) { shownVersion = s.chatVersion; shownSaving = saving; rebuild(atEnd()); }
    else for (auto& bubble : bubbles) bubble->tick();
    if (s.chatUnread > 0 && isShowing()) share.readChat();
}

void ChatPanel::rebuild(bool toEnd)
{
    const auto messages = share.messages();
    const int width = viewport.getMaximumVisibleWidth(), before = viewport.getViewPositionY();
    const bool wrote = ! messages.empty() && messages.back().mine && messages.back().number != newest;
    newest = messages.empty() ? 0 : messages.back().number;
    bubbles.clear();
    int lastMine = -1;
    for (int i = 0; i < (int) messages.size(); ++i) if (messages[(size_t) i].mine) lastMine = i;
    int y = 0;
    for (int i = 0; i < (int) messages.size(); ++i)
    {
        const auto& message = messages[(size_t) i];
        if (i > 0) y += messages[(size_t) i - 1].mine == message.mine ? 4 : 12;
        auto bubble = std::make_unique<Bubble>(*this, message, i == lastMine);
        const int height = bubble->layOut(juce::jmax(100, width - 10)); // clear of the scroll bar
        bubble->setTopLeftPosition(0, y);
        list.addAndMakeVisible(*bubble);
        bubbles.push_back(std::move(bubble));
        y += height;
    }
    // A short conversation sits just above the field, where the next message will be.
    const int spare = viewport.getHeight() - y;
    if (spare > 0) { for (auto& bubble : bubbles) bubble->setTopLeftPosition(0, bubble->getY() + spare); y += spare; }
    list.setSize(width, y);
    viewport.setViewPosition(0, toEnd || wrote ? juce::jmax(0, y - viewport.getHeight()) : before);
    empty.setVisible(messages.empty());
}

void ChatPanel::send()
{
    if (! share.say(entry.getText())) return; // what was written stays in the field
    entry.clear();
    sendButton.setEnabled(false);
    resized();
}

void ChatPanel::open(const juce::String& url)
{
    if (canPlay() && chat::youtube(url).id.isNotEmpty()) play(url, url.fromFirstOccurrenceOf("://", false, false));
    else juce::URL::createWithoutParsing(url).launchInDefaultBrowser();
}

void ChatPanel::play(const juce::String& url, const juce::String& title)
{
    const auto video = chat::youtube(url);
    if (video.id.isEmpty()) return;
    // The button that was pressed is replaced when the messages make room for the player, so its click ends first.
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<ChatPanel>(this), video, url, title]
    {
        if (safe != nullptr) safe->show(video, url, title);
    });
}

void ChatPanel::show(const chat::Video& video, const juce::String& url, const juce::String& title)
{
    videoLink = url;
    videoTitle.setText(title, juce::dontSendNotification);
    if (! player)
    {
        player = std::make_unique<Player>();
        addAndMakeVisible(*player);
        for (auto* button : {&closeButton, &browserButton}) button->setVisible(true);
        videoTitle.setVisible(true);
        player->setVisible(! isCovered);
    }
    resized();
    repaint();
    player->load(video, silent);
}

void ChatPanel::closeVideo()
{
    player.reset();
    for (auto* button : {&closeButton, &browserButton}) button->setVisible(false);
    videoTitle.setVisible(false);
    resized();
    repaint();
}

void ChatPanel::cover(bool covered)
{
    if (covered == isCovered) return;
    isCovered = covered;
    if (! player) return;
    if (covered) player->pause();
    player->setVisible(! covered);
}
