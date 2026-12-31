#include "PluginEditor.h"
#include "Style.h"
#include <numeric>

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
float fieldRadius(int height) { return juce::jmin((float) height / 2.0f, 22.0f); }

// The symbols, drawn on a square of 24 by 24. Lines unless they are solid.
struct Symbol { juce::Path lines, solid; };
Symbol symbol(const juce::String& name)
{
    Symbol s;
    const auto arc = [&](float x, float y, float radius, float from, float to)
    {
        s.lines.addCentredArc(x, y, radius, radius, 0.0f, juce::degreesToRadians(from), juce::degreesToRadians(to), true);
    };
    const auto line = [&](float x1, float y1, float x2, float y2) { s.lines.startNewSubPath(x1, y1); s.lines.lineTo(x2, y2); };
    if (name == "live")
    {
        s.solid.addEllipse(9.6f, 9.6f, 4.8f, 4.8f);
        for (const float radius : {5.6f, 9.4f}) { arc(12, 12, radius, 48, 132); arc(12, 12, radius, 228, 312); }
    }
    else if (name == "stop") s.solid.addRoundedRectangle(5.5f, 5.5f, 13.0f, 13.0f, 3.2f);
    else if (name == "record") { arc(12, 12, 9.2f, 0, 360); s.solid.addEllipse(6.6f, 6.6f, 10.8f, 10.8f); }
    else if (name == "send")
    {
        line(12, 15, 12, 3.6f);
        s.lines.startNewSubPath(7.6f, 8.0f); s.lines.lineTo(12, 3.6f); s.lines.lineTo(16.4f, 8.0f);
        s.lines.startNewSubPath(4.2f, 14.0f); s.lines.lineTo(4.2f, 17.4f); s.lines.quadraticTo(4.2f, 20.4f, 7.2f, 20.4f);
        s.lines.lineTo(16.8f, 20.4f); s.lines.quadraticTo(19.8f, 20.4f, 19.8f, 17.4f); s.lines.lineTo(19.8f, 14.0f);
    }
    else if (name == "close") { line(6.5f, 6.5f, 17.5f, 17.5f); line(17.5f, 6.5f, 6.5f, 17.5f); }
    else if (name == "pause") { s.solid.addRoundedRectangle(6.4f, 5.0f, 3.8f, 14.0f, 1.4f); s.solid.addRoundedRectangle(13.8f, 5.0f, 3.8f, 14.0f, 1.4f); }
    else if (name == "quiet")
    {
        s.solid.startNewSubPath(3.6f, 9.4f); s.solid.lineTo(6.8f, 9.4f); s.solid.lineTo(11.4f, 5.2f); s.solid.lineTo(11.4f, 18.8f);
        s.solid.lineTo(6.8f, 14.6f); s.solid.lineTo(3.6f, 14.6f); s.solid.closeSubPath();
        line(15.4f, 9.4f, 20.6f, 14.6f); line(20.6f, 9.4f, 15.4f, 14.6f);
    }
    else if (name == "chat")
    {
        s.lines.addRoundedRectangle(3.0f, 4.0f, 18.0f, 13.0f, 5.0f);
        s.solid.addTriangle(7.0f, 16.5f, 12.0f, 16.5f, 7.0f, 21.0f);
    }
    else if (name == "info") { s.solid.addEllipse(10.6f, 4.6f, 2.8f, 2.8f); line(12, 11, 12, 18.6f); }
    return s;
}

void drawSymbol(juce::Graphics& g, const juce::String& name, juce::Rectangle<float> area)
{
    const auto s = symbol(name);
    const auto fit = juce::AffineTransform::scale(area.getWidth() / 24.0f).translated(area.getX(), area.getY());
    g.strokePath(s.lines, juce::PathStrokeType(1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), fit);
    g.fillPath(s.solid, fit);
}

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
    return face(height < 28 ? 11.0f : height >= 44 ? 17.0f : 13.0f, button.getProperties()["prominent"]);
}

void ShareEditor::Look::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& fill, bool over, bool)
{
    auto* glassy = dynamic_cast<glass::Button*>(&button);
    const auto area = (glassy != nullptr ? glassy->face() : button.getLocalBounds()).toFloat().reduced(glass::swell);
    const float radius = area.getHeight() / 2;
    const bool plain = fill.isTransparent(); // text alone, until it is pointed at
    const juce::Graphics::ScopedSaveState state(g);
    if (! button.isEnabled()) g.beginTransparencyLayer(0.4f);
    if (button.isEnabled() && glassy != nullptr && glassy->pressed() > 0.0f)
        glassy->paintLens(g, plain ? control : fill);
    else if (! plain) glass::pane(g, button, area, radius, over ? fill.withMultipliedAlpha(1.6f) : fill);
    else if (over && button.isEnabled())
    {
        g.setColour(hairline);
        g.fillRoundedRectangle(area, radius);
    }
    if (! button.isEnabled()) g.endTransparencyLayer();
    if (! button.hasKeyboardFocus(true)) return;
    g.setColour(link);
    g.drawRoundedRectangle(area, radius, 2.0f);
}

void ShareEditor::Look::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool)
{
    const auto ink = button.findColour(juce::TextButton::textColourOffId).withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.4f);
    g.setColour(ink);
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
    auto* glassy = dynamic_cast<glass::Button*>(&button);
    const auto& properties = button.getProperties();
    const auto name = properties["symbol"].toString();
    if (glassy == nullptr || (! glassy->round && name.isEmpty()))
    {
        g.setFont(getTextButtonFont(button, button.getHeight()));
        g.drawText(button.getButtonText(), button.getLocalBounds().reduced(14, 0), juce::Justification::centred, true);
        return;
    }
    if (! glassy->round) // a part of the bar: its symbol above its name
    {
        const auto area = button.getLocalBounds();
        if (properties["running"]) g.setColour(danger);
        drawSymbol(g, name, juce::Rectangle<float>(22.0f, 22.0f).withCentre({area.toFloat().getCentreX(), 20.0f}));
        g.setColour(ink);
        g.setFont(face(11.0f));
        g.drawText(button.getButtonText(), area.withTrimmedTop(34).withHeight(15), juce::Justification::centred, true);
        return;
    }
    const auto circle = glassy->face().toFloat();
    if (const auto initial = properties["initial"].toString(); initial.isNotEmpty())
    {
        g.setFont(face(circle.getHeight() * 0.36f));
        g.drawText(initial, circle, juce::Justification::centred);
    }
    else drawSymbol(g, name, juce::Rectangle<float>(18.0f, 18.0f).withCentre(circle.getCentre()));
    // The number is in the control's name and beside the message; here a dot leaves the symbol clear.
    if (properties["badge"])
    {
        g.setColour(text);
        g.fillEllipse(juce::Rectangle<float>(8.0f, 8.0f).withCentre({circle.getCentreX() + circle.getWidth() * 0.32f, circle.getCentreY() - circle.getHeight() * 0.32f}));
    }
    if (properties["here"])
    {
        g.setColour(good);
        g.fillEllipse(juce::Rectangle<float>(9.0f, 9.0f).withCentre({circle.getCentreX() + circle.getWidth() * 0.34f, circle.getCentreY() + circle.getHeight() * 0.34f}));
    }
    if (glassy->caption == 0) return;
    g.setColour(ink);
    g.setFont(face(12.0f));
    g.drawText(properties["caption"].toString(), button.getLocalBounds().reduced(gap / 2, 0).removeFromBottom(glassy->caption), juce::Justification::centredBottom, true);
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
    g.setColour(hairline);
    g.fillRoundedRectangle(track, track.getHeight() / 2);
    g.setColour(text);
    g.fillRoundedRectangle(track.withWidth(track.getWidth() * (float) juce::jlimit(0.0, 1.0, progress)), track.getHeight() / 2);
}

void ShareEditor::Look::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    glass::pane(g, editor, juce::Rectangle<float>((float) width, (float) height), fieldRadius(height), juce::Colour(0x12ffffff));
}

void ShareEditor::Look::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    const bool focused = editor.hasKeyboardFocus(true) && ! editor.isReadOnly();
    g.setColour(focused ? link : hairline);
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
        {"Delay", heard > 0 && s.hearing ? milliseconds(n.delayMs) : none},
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
    glass::pane(g, *this, getLocalBounds().toFloat(), 20.0f, control);
    auto area = getLocalBounds().reduced(margin, 14);
    const int column = (area.getWidth() + gap) / 4, line = 34;
    for (size_t i = 0; i < cells.size(); ++i)
    {
        auto cell = juce::Rectangle<int>(area.getX() + (int) (i % 4) * column, i < 4 ? area.getY() : area.getBottom() - line, column - gap, line);
        g.setColour(muted);
        g.setFont(face(11.0f));
        g.drawText(cells[i].label, cell.removeFromTop(15), juce::Justification::centredLeft);
        g.setColour(text);
        g.setFont(face(12.0f));
        g.drawFittedText(cells[i].value, cell.withTrimmedTop(2), juce::Justification::centredLeft, 1, 0.85f);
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
    prominent(accept, true);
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
    resized();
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
    resized();
    repaint();
}

void ShareEditor::OfferPanel::showRing(const juce::String& from, bool byName)
{
    about = About::ring;
    title = "Want to sesh?";
    name = from.isEmpty() ? juce::String("Someone you connected with") : from;
    extension = name.substring(0, 1);
    detail = byName ? "Accepting shows them your IP address." : "They are asking now. No code is needed.";
    setVisible(true);
    toFront(false);
    resized();
    repaint();
}

// As tall as what it says.
juce::Rectangle<int> ShareEditor::OfferPanel::card() const
{
    const int across = juce::jmin(340, getWidth() - 2 * margin);
    const int words = height(name, face(15.0f, true), across - 2 * apart, 2);
    return getLocalBounds().withSizeKeepingCentre(across, apart + 18 + gap + 80 + gap + words + close + 16 + apart + controlHeight + apart);
}

void ShareEditor::OfferPanel::paintBehind(juce::Graphics& g) { glass::pane(g, *this, card().toFloat(), 32.0f, control); }

void ShareEditor::OfferPanel::paint(juce::Graphics& g)
{
    // The window goes out of focus behind the question.
    if (auto* window = dynamic_cast<glass::Surface*>(getParentComponent())) g.drawImage(window->frosted(), getLocalBounds().toFloat());
    g.fillAll(background.withAlpha(0.35f));
    glass::shadow(g, card().toFloat(), 32.0f);
    paintBehind(g);
    g.setColour(muted);
    g.setFont(face(13.0f));
    g.drawText(title, titleArea, juce::Justification::centred);
    const auto icon = this->icon.toFloat();
    glass::shape(g, icon, about == About::ring ? 40.0f : 20.0f, control);
    g.setColour(text);
    if (about == About::live) drawSymbol(g, "live", icon.reduced(24.0f));
    else
    {
        g.setFont(face(about == About::ring ? 34.0f : 19.0f, true));
        g.drawFittedText(extension.isEmpty() ? "?" : extension.toUpperCase(), icon.toNearestInt().reduced(6), juce::Justification::centred, 1);
    }
    g.setFont(face(15.0f, true));
    g.drawFittedText(name, nameArea, juce::Justification::centred, 2, 1.0f);
    g.setFont(face(12.0f));
    g.setColour(muted);
    g.drawText(detail, detailArea, juce::Justification::centred);
}

void ShareEditor::OfferPanel::resized()
{
    auto area = card().reduced(apart);
    titleArea = area.removeFromTop(18);
    area.removeFromTop(gap);
    icon = area.removeFromTop(80).withSizeKeepingCentre(80, 80);
    area.removeFromTop(gap);
    auto row = area.removeFromBottom(controlHeight).expanded((int) glass::swell);
    area.removeFromBottom(apart);
    detailArea = area.removeFromBottom(16);
    nameArea = area.withTrimmedBottom(close);
    const int each = (row.getWidth() - gap + 2 * (int) glass::swell) / 2;
    decline.setBounds(row.removeFromLeft(each));
    accept.setBounds(row.removeFromRight(each));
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
    agree.setBounds(getLocalBounds().reduced(margin).removeFromBottom(44).withSizeKeepingCentre(180, 44));
}

ShareEditor::ShareEditor(ShareProcessor& owner) : AudioProcessorEditor(owner), share(owner)
{
    setLookAndFeel(&look);
    const auto style = [this](juce::Label& label, float size, juce::Colour ink, bool bold = false)
    {
        addChildComponent(label);
        label.setFont(face(size, bold));
        label.setColour(juce::Label::textColourId, ink);
        label.setJustificationType(juce::Justification::centredTop);
        label.setBorderSize({});
        label.setMinimumHorizontalScale(1.0f);
    };
    style(headline, 26.0f, text, true);
    style(detail, 13.0f, muted);
    style(roomCode, 60.0f, text, true);
    style(transferText, 12.0f, text);
    style(receivedHeading, 12.0f, muted);
    style(notice, 12.0f, muted);
    notice.setJustificationType(juce::Justification::centred);
    roomCode.setJustificationType(juce::Justification::centred);
    transferText.setJustificationType(juce::Justification::centred);
    style(version, 11.0f, muted);
    headline.setVisible(true);
    detail.setVisible(true);
    notice.setVisible(true);

    for (auto* button : {&startButton, &joinButton, &reconnectButton, &endButton, &connectButton, &copyButton, &pasteButton,
                         &findButton, &signInButton, &askButton, &signOutButton,
                         &chatButton, &sendButton, &liveButton, &recordButton, &listenButton, &pauseButton, &updateButton, &networkButton})
    {
        addChildComponent(*button);
        colour(*button, control);
    }
    for (auto* button : {&connectButton, &updateButton, &signInButton, &askButton}) prominent(*button, true);
    for (auto* button : {&liveButton, &recordButton, &sendButton, &pauseButton, &listenButton}) colour(*button, juce::Colours::transparentBlack);
    for (auto* button : {&endButton, &chatButton, &networkButton}) button->round = true;
    endButton.getProperties().set("symbol", "close");
    pauseButton.getProperties().set("symbol", "pause");
    listenButton.getProperties().set("symbol", "quiet");
    sendButton.getProperties().set("symbol", "send");
    chatButton.getProperties().set("symbol", "chat");
    networkButton.getProperties().set("symbol", "info");
    networkButton.onClick = [this]
    {
        share.showNetwork = ! share.showNetwork;
        const int more = NetworkPanel::added;
        const int high = getHeight() + (share.showNetwork ? more : -more);
        limitSize();
        setSize(getWidth(), juce::jmax(high, smallest().y));
        refresh();
    };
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
    ownCode.setFont(face(12.0f));
    ownCode.setBorder({10, 14, 10, 8});
    ownCode.setScrollBarThickness(8);
    look.setColour(juce::ScrollBar::thumbColourId, light);
    ownCode.setColour(juce::TextEditor::backgroundColourId, panel);
    ownCode.setColour(juce::TextEditor::textColourId, text);
    ownCode.setColour(juce::TextEditor::outlineColourId, panel);
    addChildComponent(roomEntry);
    roomEntry.setJustification(juce::Justification::centred);
    roomEntry.setFont(face(30.0f, true));
    roomEntry.setTextToShowWhenEmpty("ABC123", muted.withAlpha(0.5f));
    roomEntry.setColour(juce::TextEditor::backgroundColourId, panel);
    roomEntry.setColour(juce::TextEditor::textColourId, text);

    startButton.onClick = [this] { if (shortCodes) share.hostRoom(); else share.startHost(); refresh(); };
    joinButton.onClick = [this]
    {
        share.endSession();
        joining = true;
        finding = false;
        roomEntry.clear();
        refresh();
        if (roomEntry.isShowing()) roomEntry.grabKeyboardFocus();
    };
    reconnectButton.onClick = [this] { share.reconnect(); refresh(); };
    endButton.onClick = [this] { joining = finding = false; share.account.cancelSignIn(); share.endSession(); refresh(); };
    addChildComponent(usernameEntry);
    usernameEntry.setTitle("Their username");
    usernameEntry.setJustification(juce::Justification::centred);
    usernameEntry.setFont(face(17.0f));
    usernameEntry.setInputRestrictions(People::longestName);
    usernameEntry.setTextToShowWhenEmpty("username", muted.withAlpha(0.5f));
    usernameEntry.setColour(juce::TextEditor::textColourId, text);
    findButton.onClick = [this]
    {
        share.endSession();
        finding = true;
        refresh();
        if (usernameEntry.isShowing()) usernameEntry.grabKeyboardFocus();
    };
    signInButton.onClick = [this]
    {
        share.dismissMessage();
        if (share.account.snapshot().signingIn) share.account.cancelSignIn(); else share.account.signIn();
        refresh();
    };
    signOutButton.onClick = [this] { share.account.signOut(); refresh(); };
    askButton.onClick = [this] { share.askUsername(usernameEntry.getText()); refresh(); };
    usernameEntry.onReturnKey = askButton.onClick;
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
        contact.round = true;
        contact.caption = 20;
        contact.onClick = [this, &contact] { share.askToConnect(contact.getComponentID()); refresh(); };
    }
    style(nameLabel, 12.0f, muted);
    nameLabel.setText("Your name, as they see it", juce::dontSendNotification);
    nameLabel.setJustificationType(juce::Justification::centredRight);
    addChildComponent(nameEntry);
    for (juce::Component* each : std::initializer_list<juce::Component*> {&nameEntry, &nameLabel, &transferText}) each->setComponentID("may hide"); // or be shortened, when the window is small
    nameEntry.setTitle("Your name");
    nameEntry.setFont(face(13.0f));
    nameEntry.setIndents(14, 8);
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
        setSize(width, juce::jmax(getHeight(), smallest().y));
        refresh();
        if (share.showChat) chat.write();
    };
    pause.agree.onClick = [this] { share.agreeToPause(); refresh(); };
    setResizable(true, true);
    limitSize();
    setSize(widthAtFirst + (share.showChat ? chatWidth : 0), juce::jmax(heightAtFirst, smallest().y) + (share.showNetwork ? NetworkPanel::added : 0));
    startTimerHz(10);
    refresh();
}

ShareEditor::~ShareEditor() { stopTimer(); setLookAndFeel(nullptr); }

// The chat takes its width beside everything else, and the network its height below it, so nothing is covered when they open.
juce::Point<int> ShareEditor::smallest() const
{
    return {420 + (share.showChat ? ChatPanel::narrowest : 0), (share.showChat ? 420 : 380) + (share.showNetwork ? NetworkPanel::added : 0)};
}

void ShareEditor::limitSize()
{
    const auto least = smallest();
    setResizeLimits(least.x, least.y, least.x + 780, 1000);
}

void ShareEditor::paintBehind(juce::Graphics& g)
{
    g.setOpacity(1.0f);
    g.drawImage(backdrop.picture(), getLocalBounds().toFloat());
    if (group.isEmpty()) return;
    const auto area = group.toFloat().reduced(glass::swell);
    glass::shadow(g, area, area.getHeight() / 2);
    {
        // The window is its own surface, so the blurred picture is drawn here and not looked up.
        const juce::Graphics::ScopedSaveState state(g);
        juce::Path outline;
        outline.addRoundedRectangle(area, area.getHeight() / 2);
        g.reduceClipRegion(outline);
        g.drawImage(backdrop.frosted(), getLocalBounds().toFloat());
    }
    glass::shape(g, area, area.getHeight() / 2, control, backdrop.frosted(), getLocalBounds().toFloat());
}

// Along the top is what leaves the screen, along the bottom the bar and above it events and received files, and in the
// middle the words with the controls that belong to them. The middle does not move when something appears at the bottom,
// unless it has to make room. Distances are between what is seen: a control rests a little inside its bounds.
void ShareEditor::resized()
{
    constexpr int inside = (int) glass::swell;
    backdrop.setSize(getWidth(), getHeight());
    offer.setBounds(getLocalBounds());
    pause.setBounds(getLocalBounds());
    auto area = getLocalBounds();
    if (chat.isVisible()) chat.setBounds(area.removeFromRight(juce::jlimit(juce::jmin(ChatPanel::narrowest, getWidth() / 2), ChatPanel::widest, getWidth() - widthAtFirst)));
    area.reduce(margin, margin);
    const auto centred = [](juce::Rectangle<int> row, int across) { return row.withSizeKeepingCentre(juce::jmin(across, row.getWidth()), row.getHeight()); };

    const bool leaving = endButton.isVisible() || chatButton.isVisible() || networkButton.isVisible();
    auto tools = area.withHeight(32).expanded(inside);
    endButton.setBounds(tools.removeFromLeft(36));
    networkButton.setBounds(tools.removeFromRight(36));
    tools.removeFromRight(gap - 2 * inside);
    chatButton.setBounds(tools.removeFromRight(36));
    if (leaving) area.removeFromTop(32 + gap);

    if (version.isVisible())
    {
        version.setBounds(area.removeFromBottom(14));
        area.removeFromBottom(gap);
    }
    layOutBar(area);
    if (network.isVisible())
    {
        network.setBounds(centred(area.removeFromBottom(NetworkPanel::height), 560));
        area.removeFromBottom(gap);
    }
    // The words are as wide as is easy to read, and take only the lines they need.
    const int across = juce::jmin(380, area.getWidth());
    float points = 26.0f;
    while (points > 17.0f && width(headline.getText(), face(points, true)) > area.getWidth()) points -= 1.0f;
    headline.setFont(face(points, true));
    const int instruction = height(detail.getText(), detail.getFont(), across, 2);
    const int wrapped = balanced(detail.getText(), detail.getFont(), across, 2);
    std::vector<juce::TextButton*> choices, code;
    for (auto* choice : {&startButton, &joinButton, &findButton, &reconnectButton}) if (choice->isVisible()) choices.push_back(choice);
    for (auto* action : {&connectButton, &copyButton, &pasteButton, &signInButton, &askButton, &signOutButton}) if (action->isVisible()) code.push_back(action);
    int people = 0;
    for (auto& contact : contacts) if (contact.isVisible()) ++people;
    const int field = roomCode.isVisible() ? 76 : roomEntry.isVisible() || usernameEntry.isVisible() ? 52 : ownCode.isVisible() ? 94 : 0;
    const auto part = [](int high) { return high > 0 ? high + margin : 0; };
    const int middle = 34 + (instruction > 0 ? close + instruction : 0) + part(people > 0 ? 88 : 0) + part(layOutChoices(choices, area, false)) + part(field) + part(layOutChoices(code, area, false));

    // The name can be changed another time; what the screen is for comes first.
    const int message = notice.getText().isEmpty() ? 0 : height(notice.getText(), notice.getFont(), area.getWidth(), 2) + gap;
    const bool naming = nameEntry.isVisible() && area.getHeight() >= middle + message + gap + 32;
    if (! naming) { nameEntry.setBounds({}); nameLabel.setBounds({}); }
    else
    {
        auto row = centred(area.removeFromBottom(32), width(nameLabel.getText(), nameLabel.getFont()) + 4 + gap + 180);
        nameEntry.setBounds(row.removeFromRight(180));
        nameLabel.setBounds(row.withTrimmedRight(gap));
        area.removeFromBottom(gap);
    }
    const auto whole = area; // what the middle is centred in

    if (notice.getText().isNotEmpty() || updateButton.isVisible())
    {
        const int button = updateButton.isVisible() ? width(updateButton.getButtonText(), face(13.0f, true)) + 2 * margin : 0;
        const int beside = button > 0 ? button + gap : 0, most = juce::jmin(520, area.getWidth()) - beside;
        const int words = balanced(notice.getText(), notice.getFont(), juce::jmin(most, width(notice.getText(), notice.getFont()) + 4), 2);
        const int high = height(notice.getText(), notice.getFont(), words, 2);
        auto line = centred(area.removeFromBottom(juce::jmax(high, button > 0 ? controlHeight : 0)), words + beside);
        if (button > 0) updateButton.setBounds(line.removeFromRight(button));
        notice.setBounds(line.withTrimmedRight(button > 0 ? gap : 0));
        area.removeFromBottom(gap);
    }
    if (bar.isVisible())
    {
        bar.setBounds(centred(area.removeFromBottom(6), 320));
        area.removeFromBottom(close);
        transferText.setBounds(area.removeFromBottom(16));
        area.removeFromBottom(gap);
    }

    if (receivedHeading.isVisible()) layOutReceived(area, area.getHeight() - middle - gap);
    const int from = juce::jlimit(area.getY(), juce::jmax(area.getY(), area.getBottom() - middle), whole.getY() + (whole.getHeight() - middle) * 2 / 5);
    area.setTop(from);

    headline.setBounds(area.removeFromTop(34));
    area.removeFromTop(close);
    detail.setBounds(centred(area.removeFromTop(instruction), wrapped));
    if (people > 0)
    {
        area.removeFromTop(margin);
        const int each = juce::jmin(96, area.getWidth() / people);
        auto row = centred(area.removeFromTop(88), each * people);
        for (auto& contact : contacts) if (contact.isVisible()) contact.setBounds(row.removeFromLeft(each));
    }
    if (! choices.empty())
    {
        area.removeFromTop(margin);
        area.removeFromTop(layOutChoices(choices, area, true));
    }
    if (field > 0)
    {
        area.removeFromTop(margin);
        const auto place = area.removeFromTop(field);
        roomCode.setBounds(place);
        roomEntry.setBounds(centred(place, 240));
        usernameEntry.setBounds(centred(place, 280));
        ownCode.setBounds(centred(place, 480));
    }
    if (! code.empty())
    {
        area.removeFromTop(margin);
        layOutChoices(code, area, true);
    }
}

// Buttons of one width, side by side while they fit. A row that is not full comes first, so the first choice is on top.
int ShareEditor::layOutChoices(const std::vector<juce::TextButton*>& buttons, juce::Rectangle<int> area, bool place) const
{
    if (buttons.empty()) return 0;
    constexpr int inside = (int) glass::swell;
    int each = 120;
    for (auto* button : buttons) each = juce::jmax(each, width(button->getButtonText(), face(13.0f, true)) + 2 * margin);
    const int count = (int) buttons.size(), fit = juce::jlimit(1, count, (area.getWidth() + gap) / (each + gap)), rows = (count + fit - 1) / fit;
    if (place)
    {
        // The prominent one leads.
        auto order = buttons;
        std::stable_sort(order.begin(), order.end(), [](auto* a, auto* b) { return (bool) a->getProperties()["prominent"] && ! (bool) b->getProperties()["prominent"]; });
        size_t next = 0;
        for (int row = 0; row < rows; ++row)
        {
            const int here = row == 0 ? count - fit * (rows - 1) : fit;
            auto line = area.removeFromTop(controlHeight).withSizeKeepingCentre(here * each + (here - 1) * gap, controlHeight);
            for (int i = 0; i < here; ++i) { order[next++]->setBounds(line.removeFromLeft(each).expanded(inside)); line.removeFromLeft(gap); }
            area.removeFromTop(gap);
        }
    }
    return rows * controlHeight + (rows - 1) * gap;
}

// The newest first, in one row, or two when there is height to spare. The heading says how many are left out.
void ShareEditor::layOutReceived(juce::Rectangle<int>& area, int spare)
{
    constexpr int inside = (int) glass::swell, least = 150, high = 32;
    int count = 0;
    for (auto& handle : drags) if (handle.isVisible()) ++count;
    const int fit = juce::jmax(1, (juce::jmin(560, area.getWidth()) + gap) / (least + gap));
    const int rows = juce::jlimit(1, (count + fit - 1) / fit, (spare - 16 - 2 * gap + gap) / (high + gap));
    const int shown = juce::jmin(count, rows * fit), across = juce::jmin(shown, fit);
    auto block = area.removeFromBottom(rows * high + (rows - 1) * gap);
    area.removeFromBottom(8);
    receivedHeading.setBounds(area.removeFromBottom(16));
    area.removeFromBottom(juce::jmin(margin, gap + juce::jmax(0, spare - 32 - 16 - 8 - gap)));
    receivedHeading.setText(shown < count ? "Drag onto a track. Enlarge the window for " + juce::String(count - shown) + " more." : juce::String("Drag a file onto a track."), juce::dontSendNotification);
    const int each = juce::jmin(190, (juce::jmin(560, area.getWidth()) - (across - 1) * gap) / across);
    int index = 0;
    for (auto& handle : drags)
    {
        const bool placed = handle.isVisible() && index < shown;
        if (placed)
        {
            const int row = index / across, column = index % across, here = juce::jmin(across, shown - row * across);
            const int left = block.getCentreX() - (here * each + (here - 1) * gap) / 2;
            handle.setBounds(juce::Rectangle<int>(left + column * (each + gap), block.getY() + row * (high + gap), each, high).expanded(inside));
            ++index;
        }
        else handle.setBounds({});
    }
}

// Each part is as wide as the widest while there is room, and otherwise as wide as its own name needs.
void ShareEditor::layOutBar(juce::Rectangle<int>& area)
{
    constexpr int ends = 10, inside = (int) glass::swell;
    std::vector<juce::TextButton*> actions;
    for (auto* action : {&liveButton, &recordButton, &sendButton, &pauseButton, &listenButton}) if (action->isVisible()) actions.push_back(action);
    juce::Rectangle<int> together;
    if (! actions.empty())
    {
        const int count = (int) actions.size(), room = area.getWidth() - 2 * ends;
        std::vector<int> widths;
        int all = 0;
        for (auto* action : actions) { widths.push_back(width(action->getButtonText(), face(11.0f)) + 12); all += widths.back(); }
        const int even = juce::jmax(88, *std::max_element(widths.begin(), widths.end()));
        for (auto& each : widths) each = even * count <= room ? even : each + juce::jmax(0, room - all) / count;
        all = std::accumulate(widths.begin(), widths.end(), 0);
        auto row = area.removeFromBottom(barHeight - 2 * inside).withSizeKeepingCentre(all + 2 * ends, barHeight - 2 * inside);
        together = row.expanded(inside);
        row.reduce(ends, 2);
        for (size_t i = 0; i < actions.size(); ++i) actions[i]->setBounds(row.removeFromLeft(widths[i]));
        area.removeFromBottom(gap);
    }
    if (together == group) return;
    group = together;
    repaint();
}

// What the session is doing decides the headline, the instruction and which controls exist. Events and problems go to the
// one message line at the bottom.
void ShareEditor::refresh()
{
    auto s = share.snapshot();
    if (share.staged) share.staged(s);
    using Phase = ShareProcessor::Phase;
    const bool idle = s.phase == Phase::idle;
    if (! idle) joining = finding = false;
    const bool entering = idle && joining && ! s.lookingUp;
    const bool searching = idle && finding && ! joining && ! s.lookingUp;
    const bool choosing = idle && ! joining && ! finding && ! s.lookingUp;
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
        instruction = s.askingByName ? "They see it if they are signed in and DAW Share is open. It waits three minutes."
                    : s.askingHere ? "Your request is on their screen. You connect when they accept."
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
    else if (searching && s.account.signedIn)
    {
        title = "Who do you want to ask?";
        instruction = "Type their Puter username. Yours is " + s.account.username + ".";
    }
    else if (searching)
    {
        title = "Find by username";
        instruction = s.account.signingIn ? "Finish signing in to Puter in your browser."
                                          : "Sign in with Puter in your browser. DAW Share reads only your username.";
    }
    else
    {
        title = "DAW Share";
        instruction = ! s.people.isEmpty() && shortCodes ? "Choose someone to sesh with, or use a code."
                    : s.canReconnect ? "Reconnect to the last person, or start again."
                                     : "Start a session and read out the code, or join with theirs.";
    }
    headline.setText(title, juce::dontSendNotification);
    detail.setText(instruction, juce::dontSendNotification);

    headline.setColour(juce::Label::textColourId, text);

    bool anyoneHere = false;
    const bool knowsPeople = shortCodes && ! s.people.isEmpty();
    for (size_t i = 0; i < contacts.size(); ++i)
    {
        const bool used = choosing && knowsPeople && (int) i < s.people.size();
        auto& contact = contacts[i];
        contact.setVisible(used);
        if (! used) continue;
        const auto& person = s.people.getReference((int) i);
        const auto name = person.name.isEmpty() ? juce::String("Unnamed Person") : person.name;
        anyoneHere = anyoneHere || person.here;
        contact.setComponentID(person.id);
        contact.setButtonText("Ask " + name + " to Sesh");
        contact.setTooltip(contact.getButtonText());
        contact.setDescription(person.here ? "Has DAW Share open" : "");
        auto& properties = contact.getProperties();
        if (properties["here"] == juce::var(person.here) && properties["person"] == juce::var(person.id) && properties["caption"] == juce::var(name)) continue;
        properties.set("here", person.here);
        properties.set("person", person.id);
        properties.set("caption", name);
        properties.set("initial", name.substring(0, 1).toUpperCase());
        contact.repaint();
    }
    nameLabel.setVisible(choosing && shortCodes);
    nameEntry.setVisible(choosing && shortCodes);
    startButton.setVisible(choosing);
    joinButton.setVisible(choosing);
    reconnectButton.setVisible(choosing && s.canReconnect);
    findButton.setVisible(choosing && shortCodes && s.account.offered);
    signInButton.setVisible(searching && ! s.account.signedIn);
    signInButton.setButtonText(s.account.signingIn ? "Cancel Sign-In" : "Sign In with Puter");
    usernameEntry.setVisible(searching && s.account.signedIn);
    askButton.setVisible(usernameEntry.isVisible());
    signOutButton.setVisible(usernameEntry.isVisible());
    prominent(startButton, ! anyoneHere && (knowsPeople || ! s.canReconnect));
    prominent(reconnectButton, ! knowsPeople);
    endButton.setVisible(! choosing);
    endButton.setButtonText(entering || searching ? "Back" : s.open ? "Disconnect" : lost ? "Stop" : "Cancel");
    endButton.setTooltip(endButton.getButtonText());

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
    chatButton.setTooltip(chatButton.getButtonText());
    chatButton.getProperties().set("badge", ! share.showChat && s.chatUnread > 0);
    prominent(chatButton, share.showChat);
    chat.setVisible(share.showChat);
    chat.update(s);

    const bool canCapture = s.open || lost;
    sendButton.setVisible(s.open);
    liveButton.setVisible(share.canStream && (canCapture || s.live));
    liveButton.setEnabled(s.live || ! s.recording);
    liveButton.setButtonText(s.live ? "Stop" : "Go Live");
    liveButton.getProperties().set("symbol", s.live ? "stop" : "live");
    liveButton.getProperties().set("running", s.live);
    recordButton.setVisible(share.canStream && (canCapture || s.recording));
    recordButton.setEnabled(s.recording || ! s.live);
    recordButton.setButtonText(s.recording ? "Stop and Send" : "Record");
    recordButton.getProperties().set("symbol", s.recording ? "stop" : "record");
    recordButton.getProperties().set("running", s.recording);
    listenButton.setVisible(s.open && s.listening);
    pauseButton.setVisible(s.open);
    pauseButton.setButtonText(s.pauseRequest == Request::none ? "Ask to Pause" : "Cancel Request");

    const bool transferring = s.open && s.total > 0 && s.done < s.total;
    progress = transferring ? (double) s.done / (double) s.total : 0.0;
    bar.setVisible(transferring);
    transferText.setVisible(transferring);
    transferText.setText(transferring ? juce::String(s.sending ? "Sending " : "Receiving ") + sizeText(s.done) + " of " + sizeText(s.total) + ": " + s.name
                                      : juce::String(), juce::dontSendNotification);

    transferText.setTooltip(s.name);
    receivedHeading.setVisible(! s.clips.isEmpty());
    for (size_t n = 0; n < drags.size(); ++n)
    {
        const bool used = (int) n < s.clips.size();
        drags[n].staged = used ? juce::File(s.clips[(int) n]) : juce::File();
        drags[n].setButtonText(drags[n].staged.getFileName());
        drags[n].setTooltip(drags[n].staged.getFileName());
        drags[n].setComponentID("may hide");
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
    else if (idle && s.account.error.isNotEmpty()) { message = s.account.error; ink = danger; }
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
        message << (message.isEmpty() ? "" : message.endsWithChar('.') ? " " : ". ") << s.takesWaiting << (s.takesWaiting == 1 ? " take waiting to be sent" : " takes waiting to be sent");
    notice.setText(message, juce::dontSendNotification);
    notice.setTooltip(message);
    notice.setColour(juce::Label::textColourId, ink);

    juce::String versions = "DAW Share " + juce::String(DAW_SHARE_VERSION);
    if (const juce::String build(DAW_SHARE_BUILD); build.isNotEmpty()) versions << " (" << build << ")";
    if (s.open) versions << (s.peerVersion.isNotEmpty() ? ", they have " + s.peerVersion : juce::String(", their version is unknown"));
    version.setText(versions, juce::dontSendNotification);
    networkButton.setVisible(! choosing && ! entering && ! searching);
    network.setVisible(share.showNetwork && networkButton.isVisible());
    version.setVisible(choosing || network.isVisible());
    if (network.isVisible()) network.update(s);
    networkButton.setButtonText(share.showNetwork ? "Hide Network" : "Show Network");
    networkButton.setTooltip(networkButton.getButtonText());
    prominent(networkButton, share.showNetwork);

    if (s.open && s.offerName.isNotEmpty()) offer.show(s.offerName, s.offerSize);
    else if (s.open && s.liveOffered) offer.showLive();
    else if (! s.open && s.rung) offer.showRing(s.ringFrom, s.ringByName);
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
