#include "PluginEditor.h"
#include "Style.h"

using namespace style;

namespace
{
juce::String sizeText(uint64_t bytes)
{
    return bytes >= (1ull << 30) ? juce::String((double) bytes / (1 << 30), 2) + " GiB"
         : bytes >= (1ull << 20) ? juce::String((double) bytes / (1 << 20), 1) + " MiB"
         : bytes >= (1ull << 10) ? juce::String((double) bytes / (1 << 10), 1) + " KiB"
                                 : juce::String((juce::int64) bytes) + " bytes";
}

// Named from the extension only; the content is not inspected.
juce::String typeText(const juce::String& extension)
{
    const auto ext = extension.toLowerCase();
    const auto is = [&](const char* list) { return juce::StringArray::fromTokens(list, " ", "").contains(ext); };
    if (is("wav aif aiff flac mp3 m4a ogg caf")) return ext.toUpperCase() + " audio";
    if (is("mid midi")) return "MIDI file";
    if (is("fxp fxb vstpreset aupreset adg adv fst nmsv")) return "Preset";
    if (is("als flp logicx ptx cpr rpp band")) return "DAW project";
    if (is("zip rar 7z tar gz")) return "Archive";
    if (is("png jpg jpeg gif heic")) return "Image";
    if (is("mp4 mov m4v")) return "Video";
    if (is("app exe msi dmg pkg sh command bat ps1 scr js vbs jar")) return "Program or script (can run code)";
    return ext.isEmpty() ? juce::String("Unknown type") : ext.toUpperCase() + " file";
}

// A field of one line is a pill; a taller one keeps the same corners.
float fieldRadius(int height) { return juce::jmin((float) height / 2.0f, controlHeight / 2.0f); }
}

ShareEditor::Look::Look()
{
    setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.6f));
    setColour(juce::TextEditor::highlightedTextColourId, text);
    setColour(juce::CaretComponent::caretColourId, text);
    setColour(juce::TooltipWindow::backgroundColourId, panel);
}

juce::Font ShareEditor::Look::getTextButtonFont(juce::TextButton& button, int height)
{
    return face(height < 28 ? 11.0f : height >= barHeight - 8 ? 14.0f : 13.0f, button.getProperties()["prominent"]);
}

void ShareEditor::Look::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& fill, bool over, bool)
{
    const auto area = button.getLocalBounds().toFloat().reduced(glass::swell);
    const bool plain = fill.isTransparent(); // text alone, until it is pointed at
    auto* pressable = dynamic_cast<glass::Button*>(&button);
    if (button.isEnabled() && pressable != nullptr && pressable->pressed() > 0.0f) pressable->paintLens(g, plain ? control : fill);
    else if (! plain) glass::shape(g, area, 1000.0f, (over ? fill.brighter(0.12f) : fill).withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.4f));
    else if (over && button.isEnabled())
    {
        g.setColour(hairline);
        g.fillRoundedRectangle(area, area.getHeight() / 2);
    }
    if (! button.hasKeyboardFocus(true)) return;
    g.setColour(accent.brighter(0.4f));
    g.drawRoundedRectangle(area, area.getHeight() / 2, 2.0f);
}

void ShareEditor::Look::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool)
{
    g.setColour(button.findColour(juce::TextButton::textColourOffId).withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.4f));
    if (button.getProperties()["arrow"])
    {
        const auto middle = button.getLocalBounds().toFloat().getCentre();
        juce::Path arrow;
        arrow.startNewSubPath(middle.translated(0.0f, 5.5f));
        arrow.lineTo(middle.translated(0.0f, -5.5f));
        arrow.startNewSubPath(middle.translated(-4.5f, -1.0f));
        arrow.lineTo(middle.translated(0.0f, -5.5f));
        arrow.lineTo(middle.translated(4.5f, -1.0f));
        g.strokePath(arrow, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }
    g.setFont(getTextButtonFont(button, button.getHeight()));
    g.drawText(button.getButtonText(), button.getLocalBounds().reduced(6, 0), juce::Justification::centred, true);
}

// One short curve that follows the corner of the window.
void ShareEditor::Look::drawCornerResizer(juce::Graphics& g, int width, int height, bool over, bool dragging)
{
    juce::Path curve;
    const float side = (float) juce::jmin(width, height), end = side - 5.0f;
    curve.startNewSubPath(end, side * 0.4f);
    curve.quadraticTo(end, end, side * 0.4f, end);
    g.setColour(muted.withAlpha(over || dragging ? 0.9f : 0.4f));
    g.strokePath(curve, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void ShareEditor::Look::drawProgressBar(juce::Graphics& g, juce::ProgressBar&, int width, int height, double progress, const juce::String&)
{
    const juce::Rectangle<float> track(0.0f, 0.0f, (float) width, (float) height);
    g.setColour(panel);
    g.fillRoundedRectangle(track, track.getHeight() / 2);
    g.setColour(accent);
    g.fillRoundedRectangle(track.withWidth(track.getWidth() * (float) juce::jlimit(0.0, 1.0, progress)), track.getHeight() / 2);
}

void ShareEditor::Look::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor&)
{
    g.setColour(control);
    g.fillRoundedRectangle(0.0f, 0.0f, (float) width, (float) height, fieldRadius(height));
}

void ShareEditor::Look::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    const bool focused = editor.hasKeyboardFocus(true) && ! editor.isReadOnly();
    g.setColour(focused ? accent.brighter(0.4f) : hairline);
    g.drawRoundedRectangle(juce::Rectangle<float>((float) width, (float) height).reduced(focused ? 1.0f : 0.5f), fieldRadius(height), focused ? 2.0f : 1.0f);
}

void ShareEditor::NetworkPanel::update(const ShareProcessor::SessionState& s)
{
    const auto time = juce::Time::getMillisecondCounter();
    const double seconds = (time - measuredAt) / 1000.0;
    if (seconds < 1.0) return;
    const auto& n = s.network;
    // Totals start again from zero with each connection; the first second after that has nothing to compare with.
    const bool measured = s.open && measuredAt != 0 && seconds < 3.0 && n.sent >= before.sent && n.received >= before.received;
    const juce::String none = juce::String::fromUTF8("\xe2\x80\x93");
    const auto speed = [&](uint64_t now, uint64_t then)
    {
        return measured ? juce::String((double) (now - then) * 8.0 / seconds / 1.0e6, 2) + " Mbit/s" : none;
    };
    const auto quality = [&](uint64_t all, uint64_t lossless, const char* idle) -> juce::String
    {
        if (! measured) return none;
        if (all == 0) return idle;
        if (lossless == all) return "Lossless";
        return lossless == 0 ? juce::String("Compressed") : juce::String(juce::jlimit(1, 99, (int) (100.0 * (double) lossless / (double) all))) + "% lossless";
    };
    const auto heard = n.heard - before.heard, substitute = n.heardPreview - before.heardPreview + n.heardMissing - before.heardMissing;
    const auto milliseconds = [&](double value) { return s.open && value >= 0.0 ? juce::String(juce::roundToInt(value)) + " ms" : none; };
    cells = {{
        {"Sending", quality(n.blocks - before.blocks, n.uncompressed - before.uncompressed, "Nothing")},
        {"Upload", speed(n.sent, before.sent)},
        {"Round trip", milliseconds(n.roundTripMs)},
        {"Route", ! s.open ? none : s.route.contains("IPv6") ? juce::String("Direct, IPv6") : s.route.contains("IPv4") ? juce::String("Direct, IPv4") : none},
        {"Hearing", quality(heard, heard - juce::jmin(heard, substitute), "Nothing")},
        {"Download", speed(n.received, before.received)},
        {"Playback delay", heard > 0 && s.hearing ? milliseconds(n.delayMs) : none},
        {"Dropouts", s.open ? juce::String((juce::int64) n.dropouts) : none},
    }};
    before = n;
    measuredAt = time;
    juce::StringArray spoken;
    for (const auto& c : cells) spoken.add(c.label + " " + (c.value == none ? juce::String("unknown") : c.value));
    setDescription(spoken.joinIntoString(", "));
    repaint();
}

void ShareEditor::NetworkPanel::paint(juce::Graphics& g)
{
    glass::shape(g, getLocalBounds().toFloat(), card, control);
    auto area = getLocalBounds().reduced(16, 10);
    const int rowHeight = area.getHeight() / 2, column = area.getWidth() / 4;
    for (size_t i = 0; i < cells.size(); ++i)
    {
        auto cell = juce::Rectangle<int>(area.getX() + (int) (i % 4) * column, area.getY() + (int) (i / 4) * rowHeight, column - 8, rowHeight);
        g.setColour(muted);
        g.setFont(face(11.0f));
        g.drawText(cells[i].label, cell.removeFromTop(16), juce::Justification::bottomLeft);
        g.setColour(text);
        g.setFont(face(13.0f));
        g.drawText(cells[i].value, cell.removeFromTop(18), juce::Justification::centredLeft);
    }
}

ShareEditor::OfferPanel::OfferPanel()
{
    for (auto* button : {&decline, &accept})
    {
        addAndMakeVisible(*button);
        button->setColour(juce::TextButton::textColourOffId, text);
        button->setColour(juce::TextButton::buttonColourId, control);
    }
    accept.setColour(juce::TextButton::buttonColourId, accent);
    accept.setColour(juce::TextButton::textColourOffId, onFill);
    accept.getProperties().set("prominent", true);
    decline.onClick = [this] { if (onAnswer) onAnswer(false); };
    accept.onClick = [this] { if (onAnswer) onAnswer(true); };
}

void ShareEditor::OfferPanel::show(const juce::String& fileName, uint64_t size)
{
    about = About::file;
    title = "They want to send you a file";
    name = fileName;
    extension = fileName.fromLastOccurrenceOf(".", false, false);
    if (extension == fileName) extension = {};
    detail = typeText(extension) + ", " + sizeText(size);
    setVisible(true);
    toFront(false);
    repaint();
}

void ShareEditor::OfferPanel::showLive()
{
    about = About::live;
    title = "They want you to hear their audio";
    name = "Live audio and recordings";
    extension = "wav";
    detail = "Recordings also arrive as WAV files";
    setVisible(true);
    toFront(false);
    repaint();
}

void ShareEditor::OfferPanel::showRing(const juce::String& from)
{
    about = About::ring;
    title = "Want to sesh?";
    name = from.isEmpty() ? juce::String("Someone you connected with") : from;
    extension = name.substring(0, 1);
    detail = "They are asking now. No code is needed.";
    setVisible(true);
    toFront(false);
    repaint();
}

juce::Rectangle<int> ShareEditor::OfferPanel::card() const { return getLocalBounds().withSizeKeepingCentre(360, 294); }

void ShareEditor::OfferPanel::paintBehind(juce::Graphics& g) { glass::shape(g, card().toFloat(), 26.0f, raised); }

void ShareEditor::OfferPanel::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colours::black.withAlpha(0.6f));
    auto area = card();
    glass::shadow(g, area.toFloat(), 26.0f);
    paintBehind(g);
    area.reduce(20, 18);
    g.setColour(text);
    g.setFont(face(13.0f));
    g.drawText(title, area.removeFromTop(22), juce::Justification::centred);
    area.removeFromTop(14);
    const auto icon = area.removeFromTop(92).withSizeKeepingCentre(74, 92).toFloat();
    g.setColour(text);
    g.fillRoundedRectangle(icon, 14.0f);
    g.setColour(background);
    g.setFont(face(15.0f, true));
    g.drawFittedText(extension.isEmpty() ? "?" : extension.toUpperCase(), icon.toNearestInt().reduced(6), juce::Justification::centred, 1);
    area.removeFromTop(10);
    g.setColour(text);
    g.setFont(face(15.0f, true));
    g.drawFittedText(name, area.removeFromTop(44), juce::Justification::centred, 2);
    g.setFont(face(12.0f));
    g.setColour(muted);
    g.drawText(detail, area.removeFromTop(20), juce::Justification::centred);
}

void ShareEditor::OfferPanel::resized()
{
    auto row = card().reduced(20, 18).removeFromBottom(controlHeight);
    decline.setBounds(row.removeFromLeft(row.getWidth() / 2 - 6));
    accept.setBounds(row.withTrimmedLeft(12));
}

ShareEditor::PausePanel::PausePanel()
{
    setTitle("They are asking you to pause");
    addAndMakeVisible(agree);
    colour(agree, onFill, stopping);
    agree.getProperties().set("prominent", true);
}

void ShareEditor::PausePanel::paint(juce::Graphics& g)
{
    // A slow change of brightness, one cycle in two seconds, is noticed from the side of the eye.
    const double cycle = std::sin(juce::Time::getMillisecondCounter() * juce::MathConstants<double>::pi / 1000.0);
    g.fillAll(stopping.interpolatedWith(juce::Colour(0xff7a000c), (float) (0.5 - 0.5 * cycle)));
    auto area = getLocalBounds().reduced(margin).withTrimmedBottom(56);
    const float size = juce::jmin((float) area.getWidth() * 0.27f, (float) area.getHeight() * 0.55f);
    auto words = area.withSizeKeepingCentre(area.getWidth(), (int) (size * 1.55f));
    g.setColour(onFill);
    g.setFont(face(size, true));
    g.drawText("PAUSE", words.removeFromTop((int) (size * 1.1f)), juce::Justification::centred);
    g.setFont(face(juce::jmax(18.0f, size * 0.17f)));
    g.drawText("They want to talk to you", words, juce::Justification::centred);
}

void ShareEditor::PausePanel::resized()
{
    agree.setBounds(getLocalBounds().reduced(margin).removeFromBottom(40).withSizeKeepingCentre(180, 40));
}

ShareEditor::ShareEditor(ShareProcessor& owner) : AudioProcessorEditor(owner), share(owner)
{
    setLookAndFeel(&look);
    const auto style = [this](juce::Label& label, float size, juce::Colour ink, bool bold = false)
    {
        addChildComponent(label);
        label.setFont(face(size, bold));
        label.setColour(juce::Label::textColourId, ink);
        label.setJustificationType(juce::Justification::topLeft);
        label.setBorderSize({});
        label.setMinimumHorizontalScale(1.0f);
    };
    style(headline, 36.0f, text, true);
    style(detail, 15.0f, muted);
    style(roomCode, 44.0f, text, true);
    style(transferText, 12.0f, text);
    style(receivedHeading, 12.0f, muted);
    style(notice, 12.0f, muted);
    style(version, 11.0f, muted);
    version.setVisible(true);
    headline.setVisible(true);
    detail.setVisible(true);
    notice.setVisible(true);
    receivedHeading.setText("Received. Drag a file onto a track.", juce::dontSendNotification);

    for (auto* button : {&startButton, &joinButton, &reconnectButton, &endButton, &connectButton, &copyButton, &pasteButton,
                         &chatButton, &sendButton, &liveButton, &recordButton, &listenButton, &pauseButton, &updateButton, &networkButton})
    {
        addChildComponent(*button);
        colour(*button, control);
    }
    for (auto* button : {&connectButton, &updateButton}) prominent(*button, true);
    for (auto* button : {&recordButton, &sendButton, &pauseButton, &listenButton}) colour(*button, juce::Colours::transparentBlack);
    colour(networkButton, juce::Colours::transparentBlack, muted);
    networkButton.setVisible(true);
    networkButton.onClick = [this] { share.showNetwork = ! share.showNetwork; refresh(); };
    addChildComponent(network);
    roomEntry.setTitle("Their code");
    ownCode.setTitle("Your code");
    bar.setTitle("Transfer");
    bar.setPercentageDisplay(false);
    for (auto& handle : drags) { addChildComponent(handle); colour(handle, control); }
    addChildComponent(bar);
    bar.setColour(juce::ProgressBar::foregroundColourId, accent);
    addChildComponent(ownCode);
    ownCode.setMultiLine(true, true);
    ownCode.setReadOnly(true);
    ownCode.setColour(juce::TextEditor::backgroundColourId, panel);
    ownCode.setColour(juce::TextEditor::textColourId, text);
    ownCode.setColour(juce::TextEditor::outlineColourId, panel);
    addChildComponent(roomEntry);
    roomEntry.setJustification(juce::Justification::centred);
    roomEntry.setFont(face(24.0f, true));
    roomEntry.setTextToShowWhenEmpty("ABC123", muted.withAlpha(0.5f));
    roomEntry.setColour(juce::TextEditor::backgroundColourId, panel);
    roomEntry.setColour(juce::TextEditor::textColourId, text);

    startButton.onClick = [this] { if (shortCodes) share.hostRoom(); else share.startHost(); refresh(); };
    joinButton.onClick = [this]
    {
        share.endSession();
        joining = true;
        roomEntry.clear();
        refresh();
        if (roomEntry.isShowing()) roomEntry.grabKeyboardFocus();
    };
    reconnectButton.onClick = [this] { share.reconnect(); refresh(); };
    endButton.onClick = [this] { joining = false; share.endSession(); refresh(); };
    connectButton.onClick = [this] { share.joinRoom(roomEntry.getText()); refresh(); };
    roomEntry.onReturnKey = connectButton.onClick;
    copyButton.onClick = [this]
    {
        juce::SystemClipboard::copyTextToClipboard(ownCode.isVisible() ? ownCode.getText() : roomCode.getText());
        copiedUntil = juce::Time::getMillisecondCounter() + 1500;
        refresh();
    };
    pasteButton.onClick = [this]
    {
        const auto pasted = juce::SystemClipboard::getTextFromClipboard().trim();
        share.dismissMessage();
        if (joining) share.startJoin(pasted); // only without a code server
        else share.applyReply(pasted);
        refresh();
    };
    sendButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser>("Send a file", juce::File(), "*", true);
        auto safe = juce::Component::SafePointer<ShareEditor>(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& selection)
            {
                if (safe == nullptr || ! selection.getResult().existsAsFile()) return;
                safe->share.dismissMessage();
                safe->share.sendFile(selection.getResult());
            });
    };
    recordButton.onClick = [this]
    {
        share.dismissMessage();
        if (share.snapshot().recording) share.stopRecording(); else share.startRecording();
        refresh();
    };
    liveButton.onClick = [this]
    {
        share.dismissMessage();
        if (share.snapshot().live) share.stopLive(); else share.startLive();
        refresh();
    };
    listenButton.onClick = [this] { share.respondToLive(false); refresh(); };
    updateButton.onClick = [this]
    {
        if (juce::URL(updateLink).launchInDefaultBrowser()) updateOpened = true;
        refresh();
    };
    if (const auto copies = Updates::installedCopies(); copies.size() > 1) extraCopy = copies[1].getFullPathName();
    addChildComponent(offer);
    offer.onAnswer = [this](bool accepted)
    {
        offer.setVisible(false);
        if (offer.about == OfferPanel::About::ring) share.answerRing(accepted);
        else if (offer.about == OfferPanel::About::live) share.respondToLive(accepted);
        else share.respondToOffer(accepted);
        refresh();
    };
    for (auto& contact : contacts)
    {
        addChildComponent(contact);
        colour(contact, control);
        contact.onClick = [this, &contact] { share.askToConnect(contact.getComponentID()); refresh(); };
    }
    for (auto& label : contactStates) style(label, 12.0f, good);
    style(nameLabel, 12.0f, muted);
    nameLabel.setText("Your name, as they see it", juce::dontSendNotification);
    addChildComponent(nameEntry);
    nameEntry.setTitle("Your name");
    nameEntry.setFont(face(13.0f));
    nameEntry.setIndents(12, 8);
    nameEntry.setInputRestrictions(People::longestName);
    nameEntry.setColour(juce::TextEditor::textColourId, text);
    nameEntry.setText(share.snapshot().myName, false);
    nameEntry.onTextChange = [this] { share.setMyName(nameEntry.getText()); };
    pauseButton.onClick = [this]
    {
        share.dismissMessage();
        if (share.snapshot().pauseRequest == ShareProcessor::SessionState::PauseRequest::none) share.askToPause();
        else share.cancelPauseRequest();
        refresh();
    };
    addChildComponent(pause);
    addChildComponent(chat);
    chatButton.onClick = [this]
    {
        share.showChat = ! share.showChat;
        const int width = getWidth() + (share.showChat ? chatWidth : -chatWidth);
        limitSize();
        setSize(width, getHeight());
        refresh();
        if (share.showChat) chat.write();
    };
    pause.agree.onClick = [this] { share.agreeToPause(); refresh(); };
    setResizable(true, true);
    limitSize();
    setSize(640 + (share.showChat ? chatWidth : 0), 440);
    startTimerHz(10);
    refresh();
}

ShareEditor::~ShareEditor() { stopTimer(); setLookAndFeel(nullptr); }

// The chat takes its width beside everything else, so nothing moves or is covered when it opens.
void ShareEditor::limitSize()
{
    const int more = share.showChat ? ChatPanel::narrowest : 0;
    setResizeLimits(560 + more, 420, 1200 + more, 900);
}

void ShareEditor::paintBehind(juce::Graphics& g)
{
    g.fillAll(background);
    if (! glow.isTransparent())
    {
        const auto source = juce::Point<float>((float) stage.getCentreX(), (float) stage.getBottom());
        const float high = (float) stage.getHeight() * 0.5f, wide = (float) stage.getWidth() * 0.72f;
        juce::FillType light(juce::ColourGradient(glow, source, glow.withAlpha(0.0f), source.translated(high, 0.0f), true));
        light.transform = juce::AffineTransform::scale(wide / high, 1.0f, source.x, source.y);
        g.setFillType(light);
        g.fillRect(getLocalBounds());
    }
    if (group.isEmpty()) return;
    const auto area = group.toFloat().reduced(glass::swell);
    glass::shadow(g, area, area.getHeight() / 2);
    glass::shape(g, area, area.getHeight() / 2, raised.withAlpha(0.72f));
    g.setColour(hairline);
    for (const int x : dividers) g.fillRect((float) x - 0.5f, area.getCentreY() - 9.0f, 1.0f, 18.0f);
}

// Hidden controls take no room, so each state is laid out from the top with only what it uses.
void ShareEditor::resized()
{
    offer.setBounds(getLocalBounds());
    pause.setBounds(getLocalBounds());
    auto area = getLocalBounds();
    if (chat.isVisible()) chat.setBounds(area.removeFromRight(juce::jlimit(juce::jmin(ChatPanel::narrowest, getWidth() / 2), ChatPanel::widest, getWidth() - 640)));
    stage = area;
    auto footer = area.removeFromBottom(36).reduced(margin, 4);
    networkButton.setBounds(footer.removeFromRight(100).translated(12, 0)); // its text ends at the margin
    version.setBounds(footer.withTrimmedTop(8));
    area.reduce(margin, 0);
    area.removeFromTop(margin);
    layOutBar(area);
    if (network.isVisible())
    {
        area.removeFromBottom(12);
        network.setBounds(area.removeFromBottom(NetworkPanel::height));
    }
    area.removeFromBottom(8);
    if (notice.getText().isNotEmpty() || updateButton.isVisible())
    {
        auto line = area.removeFromBottom(controlHeight);
        if (updateButton.isVisible()) updateButton.setBounds(line.removeFromRight(150).withTrimmedLeft(10));
        notice.setBounds(line.withTrimmedTop(9));
        area.removeFromBottom(8);
    }

    auto top = area.removeFromTop(44);
    auto corner = top.withHeight(controlHeight);
    if (endButton.isVisible()) endButton.setBounds(corner.removeFromRight(106).translated(2, 0));
    if (chatButton.isVisible()) { corner.removeFromRight(endButton.isVisible() ? 4 : 0); chatButton.setBounds(corner.removeFromRight(104)); }
    headline.setBounds(top.withRight(corner.getRight() - 8));
    // The largest size at which the words fit.
    float points = 36.0f;
    while (points > 20.0f && juce::GlyphArrangement::getStringWidth(face(points, true), headline.getText()) > (float) headline.getWidth()) points -= 2.0f;
    headline.setFont(face(points, true));
    area.removeFromTop(4);
    detail.setBounds(area.removeFromTop(40));
    area.removeFromTop(8);

    for (size_t i = 0; i < contacts.size(); ++i)
        if (contacts[i].isVisible())
        {
            auto row = area.removeFromTop(controlHeight);
            contacts[i].setBounds(row.removeFromLeft(240).translated(-2, 0)); // its edge, not its bounds, is at the margin
            contactStates[i].setBounds(row.withTrimmedLeft(12).withTrimmedTop(10));
            area.removeFromTop(2);
        }
    for (auto* choice : {&reconnectButton, &startButton, &joinButton})
        if (choice->isVisible())
        {
            choice->setBounds(area.removeFromTop(controlHeight).removeFromLeft(240).translated(-2, 0));
            area.removeFromTop(2);
        }

    if (nameEntry.isVisible())
    {
        auto row = area.removeFromTop(controlHeight);
        nameEntry.setBounds(row.removeFromLeft(240).reduced(2).translated(-2, 0));
        nameLabel.setBounds(row.withTrimmedLeft(12).withTrimmedTop(10));
    }
    if (roomCode.isVisible())
    {
        roomCode.setBounds(area.removeFromTop(64));
        if (copyButton.isVisible()) copyButton.setBounds(area.removeFromTop(controlHeight).removeFromLeft(120));
    }
    else if (roomEntry.isVisible())
    {
        auto entry = area.removeFromTop(44).removeFromLeft(320);
        connectButton.setBounds(entry.removeFromRight(110).withSizeKeepingCentre(110, controlHeight));
        roomEntry.setBounds(entry.withTrimmedRight(10));
    }
    else if (ownCode.isVisible())
    {
        auto row = area.removeFromTop(112);
        auto buttons = row.removeFromRight(130).withTrimmedLeft(8);
        ownCode.setBounds(row);
        copyButton.setBounds(buttons.removeFromTop(controlHeight));
        if (pasteButton.isVisible()) pasteButton.setBounds(buttons.removeFromTop(controlHeight + 8).withTrimmedTop(8));
        area.removeFromTop(12);
    }
    else if (pasteButton.isVisible()) pasteButton.setBounds(area.removeFromTop(controlHeight).removeFromLeft(240));

    if (bar.isVisible())
    {
        area.removeFromTop(14);
        transferText.setBounds(area.removeFromTop(20));
        bar.setBounds(area.removeFromTop(6));
    }
    if (receivedHeading.isVisible())
    {
        area.removeFromTop(16);
        receivedHeading.setBounds(area.removeFromTop(22));
        for (auto& handle : drags)
            if (handle.isVisible()) handle.setBounds(area.removeFromTop(area.getHeight() >= 34 ? 34 : 0).reduced(0, 3));
    }
}

// Go Live, and beside it the other actions in one group, along the bottom of the area it is given.
void ShareEditor::layOutBar(juce::Rectangle<int>& area)
{
    std::vector<juce::TextButton*> others;
    for (auto* action : {&recordButton, &sendButton, &pauseButton, &listenButton}) if (action->isVisible()) others.push_back(action);
    juce::Rectangle<int> together;
    std::vector<int> between;
    if (liveButton.isVisible() || ! others.empty())
    {
        auto row = area.removeFromBottom(barHeight);
        area.removeFromBottom(4);
        const auto words = [](juce::TextButton& button) { return (int) std::ceil(juce::GlyphArrangement::getStringWidth(face(14.0f, true), button.getButtonText())); };
        const int gap = liveButton.isVisible() && ! others.empty() ? 8 : 0;
        int text = liveButton.isVisible() ? words(liveButton) : 0;
        for (auto* action : others) text += words(*action);
        const int count = (int) others.size() + (liveButton.isVisible() ? 1 : 0);
        const int side = juce::jlimit(6, 22, (row.getWidth() - gap - text) / (2 * count)); // room beside each label
        row = row.withSizeKeepingCentre(text + 2 * count * side + gap, barHeight);
        if (liveButton.isVisible()) { liveButton.setBounds(row.removeFromLeft(words(liveButton) + 2 * side)); row.removeFromLeft(gap); }
        if (! others.empty()) together = row;
        for (auto* action : others)
        {
            action->setBounds(row.removeFromLeft(words(*action) + 2 * side).reduced(2, 4));
            if (action != others.back()) between.push_back(row.getX());
        }
    }
    if (together == group && between == dividers) return;
    group = together;
    dividers = between;
    repaint();
}

// What the session is doing decides the headline, the instruction and which controls exist. Events and problems go to the
// one message line at the bottom.
void ShareEditor::refresh()
{
    const auto s = share.snapshot();
    using Phase = ShareProcessor::Phase;
    const bool idle = s.phase == Phase::idle;
    if (! idle) joining = false;
    const bool entering = idle && joining && ! s.lookingUp;
    const bool choosing = idle && ! joining && ! s.lookingUp;
    const bool waiting = ! idle && ! s.open;
    const bool lost = waiting && s.reconnecting;
    // Long codes are used without a code server, or when it failed during this exchange.
    const bool exchanging = waiting && ! s.reconnecting;
    const bool longCode = exchanging && ! (shortCodes && s.viaRoom && ! s.serverFailed);
    const bool readingOut = exchanging && ! longCode && s.asking.isEmpty() && s.hosting && s.phase == Phase::awaitingReply;
    const juce::String slow = ! s.slow ? juce::String()
        : s.peerKnown && ! s.peerHasIPv6 ? "Still trying. Their network has no IPv6, so it depends on their router."
                                         : "Still trying. Both of you need IPv6, or routers that allow a direct connection.";

    juce::String title, instruction;
    if (s.open)
    {
        const int seconds = (int) s.takeSeconds;
        title = s.live ? juce::String("Live")
              : s.recording ? "Recording " + juce::String(seconds / 60) + ":" + juce::String(seconds % 60).paddedLeft('0', 2)
              : s.listening && s.hearing ? juce::String("Listening") : juce::String("Connected");
        instruction = s.live ? (! s.theyAccept ? "Waiting for them to accept your audio."
                               : s.theyHear ? "They are hearing your audio."
                               : s.cannotReport ? "Your audio is reaching them. Their version cannot confirm that it plays."
                                                : "They accepted. Nothing is playing on their side.")
                    : s.recording ? "They get the take when you stop."
                    : s.listening ? (s.hearing ? "You are hearing their audio." : "You accepted. Nothing of theirs is playing.")
                                  : "Send a file, or drop one on this window.";
    }
    using Request = ShareProcessor::SessionState::PauseRequest;
    if (s.open && s.pauseRequest != Request::none)
        instruction = s.pauseRequest == Request::shown ? "Your pause request fills their DAW Share window."
                    : s.pauseRequest == Request::hidden ? "Their DAW Share window is closed. They see your pause request when they open it."
                    : s.pauseRequest == Request::unanswered ? "Their DAW Share did not answer your pause request. They may need to update."
                                                            : "Asking them to pause.";
    if (s.open) {}
    else if (lost)
    {
        title = s.theyLeft ? "They disconnected" : "Reconnecting";
        instruction = slow.isNotEmpty() ? slow : juce::String("Waiting for them to come back. Leave this open; no code is needed.");
    }
    else if (s.asking.isNotEmpty() && s.phase == Phase::awaitingReply)
    {
        title = "Asking " + s.asking;
        instruction = s.askingHere ? "Your request is on their screen. You connect when they accept."
                                   : "Their DAW Share is not open. The request waits three minutes for them to open it.";
    }
    else if (readingOut)
    {
        title = s.room.isEmpty() ? "Getting a code" : "Read them this code";
        instruction = "It works once, for ten minutes. You connect as soon as they enter it.";
    }
    else if (longCode && s.hosting && s.phase == Phase::awaitingReply)
    {
        title = s.code.isEmpty() ? "Creating a code" : "Send them this code";
        instruction = "Then copy the code they send back and press Paste Reply.";
    }
    else if (longCode && ! s.hosting)
    {
        title = s.code.isEmpty() ? "Creating a reply code" : "Send this reply code back";
        instruction = slow.isNotEmpty() ? slow : juce::String("You connect when they paste it.");
    }
    else if (waiting) { title = "Connecting"; instruction = slow; }
    else if (s.lookingUp) title = "Looking up the code";
    else if (entering)
    {
        title = "Enter their code";
        instruction = shortCodes ? "Six letters and numbers, read to you by the other person."
                                 : "Copy the code they sent you, then press Paste Code.";
    }
    else
    {
        title = "DAW Share";
        instruction = ! s.people.isEmpty() && shortCodes ? "Ask someone you know, or use a code with someone new."
                    : s.canReconnect ? "Reconnect to the last person, or start again."
                                     : "One of you starts a session and reads out the code. The other joins with it.";
    }
    headline.setText(title, juce::dontSendNotification);
    detail.setText(instruction, juce::dontSendNotification);

    const bool capturing = s.live || s.recording;
    headline.setColour(juce::Label::textColourId, capturing && s.open ? danger : text);
    const auto light = capturing ? glowLive : s.open ? glowReady : idle && ! s.lookingUp ? juce::Colours::transparentBlack : glowWaiting;
    if (light != glow) { glow = light; repaint(); }

    bool anyoneHere = false;
    const bool knowsPeople = shortCodes && ! s.people.isEmpty();
    // Rows between the instruction and the message line. What does not fit is left out, the least needed first.
    int rows = (getHeight() - 194 - (share.showNetwork ? NetworkPanel::height + 12 : 0)) / (controlHeight + 2) - 2;
    const int room = knowsPeople ? juce::jlimit(1, (int) contacts.size(), rows - (s.canReconnect ? 2 : 1)) : 0;
    rows -= juce::jmin(room, s.people.size());
    const bool offerReconnect = s.canReconnect && (rows > 0 || ! knowsPeople);
    const bool offerName = shortCodes && rows > (offerReconnect ? 1 : 0);
    for (size_t i = 0; i < contacts.size(); ++i)
    {
        const bool used = choosing && shortCodes && (int) i < juce::jmin(room, s.people.size());
        contacts[i].setVisible(used);
        contactStates[i].setVisible(used);
        if (! used) continue;
        const auto& person = s.people.getReference((int) i);
        anyoneHere = anyoneHere || person.here;
        contacts[i].setComponentID(person.id);
        contacts[i].setButtonText("Ask " + (person.name.isEmpty() ? juce::String("Unnamed Person") : person.name) + " to Sesh");
        prominent(contacts[i], person.here);
        contactStates[i].setText(person.here ? "Has DAW Share open" : "", juce::dontSendNotification);
    }
    nameLabel.setVisible(choosing && offerName);
    nameEntry.setVisible(choosing && offerName);
    startButton.setVisible(choosing);
    joinButton.setVisible(choosing);
    reconnectButton.setVisible(choosing && offerReconnect);
    prominent(startButton, ! anyoneHere && (knowsPeople || ! s.canReconnect));
    prominent(reconnectButton, ! knowsPeople);
    endButton.setVisible(! choosing);
    endButton.setButtonText(entering ? "Back" : s.open ? "Disconnect" : lost ? "Stop" : "Cancel");

    roomEntry.setVisible(entering && shortCodes);
    connectButton.setVisible(roomEntry.isVisible());
    roomCode.setVisible(readingOut);
    roomCode.setText(s.room.isEmpty() ? juce::String("......") : s.room, juce::dontSendNotification);
    ownCode.setVisible(longCode && s.code.isNotEmpty());
    if (ownCode.getText() != s.code) ownCode.setText(s.code, false);
    copyButton.setVisible(ownCode.isVisible() || (readingOut && s.room.isNotEmpty()));
    copyButton.setButtonText(juce::Time::getMillisecondCounter() < copiedUntil ? "Copied" : "Copy Code");
    pasteButton.setVisible((entering && ! shortCodes) || (longCode && s.hosting && s.code.isNotEmpty()));
    pasteButton.setButtonText(entering ? "Paste Code" : "Paste Reply");

    chatButton.setVisible(s.open || lost || s.chatVersion > 0 || share.showChat);
    chatButton.setButtonText(share.showChat ? "Hide Chat" : s.chatUnread > 0 ? "Chat (" + juce::String(s.chatUnread) + ")" : juce::String("Chat"));
    prominent(chatButton, ! share.showChat && s.chatUnread > 0);
    chat.setVisible(share.showChat);
    chat.update(s);

    const bool canCapture = s.open || lost;
    sendButton.setVisible(s.open);
    liveButton.setVisible(share.canStream && (canCapture || s.live));
    liveButton.setEnabled(s.live || ! s.recording);
    liveButton.setButtonText(s.live ? "Stop" : "Go Live");
    prominent(liveButton, true);
    if (s.live) colour(liveButton, stopping, onFill);
    recordButton.setVisible(share.canStream && (canCapture || s.recording));
    recordButton.setEnabled(s.recording || ! s.live);
    recordButton.setButtonText(s.recording ? "Stop and Send" : "Record");
    colour(recordButton, s.recording ? stopping : juce::Colours::transparentBlack, s.recording ? onFill : text);
    listenButton.setVisible(s.open && s.listening);
    pauseButton.setVisible(s.open);
    pauseButton.setButtonText(s.pauseRequest == Request::none ? "Ask to Pause" : "Cancel Request");

    const bool transferring = s.open && s.total > 0 && s.done < s.total;
    progress = transferring ? (double) s.done / (double) s.total : 0.0;
    bar.setVisible(transferring);
    transferText.setVisible(transferring);
    transferText.setText(transferring ? juce::String(s.sending ? "Sending " : "Receiving ") + s.name + "  " + sizeText(s.done) + " of " + sizeText(s.total)
                                      : juce::String(), juce::dontSendNotification);

    receivedHeading.setVisible(! s.clips.isEmpty());
    for (size_t n = 0; n < drags.size(); ++n)
    {
        const bool used = (int) n < s.clips.size();
        drags[n].staged = used ? juce::File(s.clips[(int) n]) : juce::File();
        drags[n].setButtonText(drags[n].staged.getFileName());
        drags[n].setVisible(used);
    }

    juce::String message = s.status;
    auto ink = muted;
    if (s.hostStalled) { message = s.live ? "Your DAW has stopped or is exporting. They hear nothing." : "Your DAW has stopped or is exporting. Not recording."; ink = danger; }
    else if (s.liveMismatch && (s.live || s.recording || s.listening))
    {
        message = "Live audio needs the same DAW Share on both sides. " + juce::String(s.peerOlder ? "They need to update." : "You need to update.");
        ink = danger;
    }
    else if (s.liveDropping && (s.theyHear || s.cannotReport)) { message = "Too slow for lossless right now, so they hear compressed audio."; ink = warning; }
    else if (s.error.isNotEmpty()) { message = s.error; ink = danger; }
    else if (s.ownOutput) message = "DAW stopped: playing on default output.";
    else if (message.isEmpty() && s.peerOlder)
        message = "They have an older DAW Share" + (s.peerVersion.isEmpty() ? juce::String() : " (" + s.peerVersion + ")") + ". Ask them to update.";

    updates->check();
    auto release = updates->available();
    if (release.version.isEmpty() && Updates::isNewer(s.peerVersion, DAW_SHARE_VERSION)) release = {s.peerVersion, Updates::page()};
    updateLink = release.installer;
    if (const auto time = juce::Time::getMillisecondCounter(); lookedAt == 0 || time - lookedAt > 2000)
    {
        lookedAt = time;
        newerInstalled = Updates::waiting(Updates::replacements(), DAW_SHARE_VERSION);
    }
    const bool restart = newerInstalled.isNotEmpty();
    if (restart && ! Updates::isNewer(release.version, newerInstalled)) release = {};
    updateButton.setVisible(release.version.isNotEmpty());
    updateButton.setButtonText("Update to " + release.version);
    // Nothing here changes until the restart, so this comes before any event, but not before a problem with the audio.
    if (restart && (ink == muted || s.error.isNotEmpty()))
    {
        message = newerInstalled + " is installed. "
                + (share.wrapperType == juce::AudioProcessor::wrapperType_Undefined || share.wrapperType == juce::AudioProcessor::wrapperType_Standalone
                       ? "Quit and reopen DAW Share to use it." : "Save your project and restart your DAW to use it.");
        ink = warning;
    }
    // Windows cannot replace a plugin that a DAW has open.
    else if (message.isEmpty() && updateOpened)
        message = juce::SystemStats::getOperatingSystemType() & juce::SystemStats::Windows ? "Save your project and close your DAW, then run the installer."
                                                                                       : "Run the installer, then restart your DAW.";
    else if (message.isEmpty() && release.version.isNotEmpty()) message = "You have " + juce::String(DAW_SHARE_VERSION) + ". A newer version is out.";
    else if (message.isEmpty() && extraCopy.isNotEmpty()) message = "A second copy is installed, and your DAW may load the old one: " + extraCopy;
    else if (message.isEmpty() && s.chatUnread > 0 && ! share.showChat) message = "New message: " + s.chatLatest;
    if (s.takesWaiting > 0)
        message << (message.isEmpty() ? "" : "  ") << s.takesWaiting << (s.takesWaiting == 1 ? " take waiting to be sent" : " takes waiting to be sent");
    notice.setText(message, juce::dontSendNotification);
    notice.setColour(juce::Label::textColourId, ink);

    juce::String versions = "DAW Share " + juce::String(DAW_SHARE_VERSION);
    if (const juce::String build(DAW_SHARE_BUILD); build.isNotEmpty()) versions << " (" << build << ")";
    if (s.open) versions << (s.peerVersion.isNotEmpty() ? ", they have " + s.peerVersion : juce::String(", their version is unknown"));
    version.setText(versions, juce::dontSendNotification);
    network.setVisible(share.showNetwork);
    if (network.isVisible()) network.update(s);
    networkButton.setButtonText(share.showNetwork ? "Hide Network" : "Show Network");

    if (s.open && s.offerName.isNotEmpty()) offer.show(s.offerName, s.offerSize);
    else if (s.open && s.liveOffered) offer.showLive();
    else if (! s.open && s.rung) offer.showRing(s.ringFrom);
    else offer.setVisible(false);
    const bool pausing = s.open && s.pauseAsked;
    pause.setVisible(pausing);
    if (pausing) { pause.toFront(false); pause.repaint(); }
    chat.cover(pausing || offer.isVisible());

    resized();
}

void ShareEditor::timerCallback() { refresh(); }

void ShareEditor::filesDropped(const juce::StringArray& paths, int, int)
{
    if (!share.snapshot().open) return;
    share.dismissMessage();
    for (const auto& path : paths) if (juce::File(path).existsAsFile()) share.sendFile(juce::File(path));
}
