#include "PluginEditor.h"

namespace
{
const juce::Colour background(0xff0d1117), panel(0xff161b22), text(0xffe6edf3), accent(0xff58a6ff), danger(0xfff85149);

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
}

ShareEditor::OfferPanel::OfferPanel()
{
    for (auto* button : {&decline, &accept})
    {
        addAndMakeVisible(*button);
        button->setColour(juce::TextButton::textColourOffId, text);
    }
    decline.setColour(juce::TextButton::buttonColourId, background);
    accept.setColour(juce::TextButton::buttonColourId, accent);
    accept.setColour(juce::TextButton::textColourOffId, background);
    decline.onClick = [this] { if (onAnswer) onAnswer(false); };
    accept.onClick = [this] { if (onAnswer) onAnswer(true); };
}

void ShareEditor::OfferPanel::show(const juce::String& fileName, uint64_t size)
{
    name = fileName;
    extension = fileName.fromLastOccurrenceOf(".", false, false);
    if (extension == fileName) extension = {};
    detail = typeText(extension) + "  -  " + sizeText(size);
    setVisible(true);
    toFront(false);
    repaint();
}

juce::Rectangle<int> ShareEditor::OfferPanel::card() const { return getLocalBounds().withSizeKeepingCentre(360, 290); }

void ShareEditor::OfferPanel::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colours::black.withAlpha(0.65f));
    auto area = card();
    g.setColour(panel);
    g.fillRoundedRectangle(area.toFloat(), 16.0f);
    area.reduce(20, 18);
    g.setColour(text);
    g.setFont(juce::Font(juce::FontOptions(15.0f)));
    g.drawText("Someone wants to send you a file", area.removeFromTop(22), juce::Justification::centred);
    area.removeFromTop(14);
    const auto icon = area.removeFromTop(92).withSizeKeepingCentre(74, 92).toFloat();
    g.setColour(text);
    g.fillRoundedRectangle(icon, 8.0f);
    g.setColour(background);
    g.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold)));
    g.drawFittedText(extension.isEmpty() ? "?" : extension.toUpperCase(), icon.toNearestInt().reduced(6), juce::Justification::centred, 1);
    area.removeFromTop(10);
    g.setColour(text);
    g.setFont(juce::Font(juce::FontOptions(17.0f, juce::Font::bold)));
    g.drawFittedText(name, area.removeFromTop(44), juce::Justification::centred, 2);
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.setColour(text.withAlpha(0.7f));
    g.drawText(detail, area.removeFromTop(20), juce::Justification::centred);
}

void ShareEditor::OfferPanel::resized()
{
    auto row = card().reduced(20, 18).removeFromBottom(36);
    decline.setBounds(row.removeFromLeft(row.getWidth() / 2 - 6));
    accept.setBounds(row.withTrimmedLeft(12));
}

ShareEditor::ShareEditor(ShareProcessor& owner) : AudioProcessorEditor(owner), share(owner)
{
    for (auto* control : {&hostButton, &joinButton, &resetButton, &copyButton, &pasteButton, &sendButton})
    {
        addAndMakeVisible(*control);
        control->setColour(juce::TextButton::buttonColourId, panel);
        control->setColour(juce::TextButton::textColourOffId, text);
    }
    for (auto* label : {&step, &status, &received})
    {
        addAndMakeVisible(*label);
        label->setColour(juce::Label::textColourId, text);
        label->setMinimumHorizontalScale(1.0f);
    }
    addAndMakeVisible(ownCode);
    addAndMakeVisible(bar);
    addChildComponent(drag);
    ownCode.setMultiLine(true, true);
    ownCode.setReadOnly(true);
    ownCode.setColour(juce::TextEditor::backgroundColourId, panel);
    ownCode.setColour(juce::TextEditor::textColourId, text);
    ownCode.setColour(juce::TextEditor::outlineColourId, panel);
    bar.setColour(juce::ProgressBar::foregroundColourId, accent);
    drag.setColour(juce::TextButton::buttonColourId, text);
    drag.setColour(juce::TextButton::textColourOffId, background);

    hostButton.onClick = [this] { mode = Mode::host; lastError.clear(); if (shortCodes) share.hostRoom(); else share.startHost(); };
    joinButton.onClick = [this] { mode = Mode::join; share.endSession(); lastError.clear(); roomEntry.clear(); };
    resetButton.onClick = [this] { mode = Mode::none; share.endSession(); lastError.clear(); lastReceived.clear(); drag.staged = juce::File(); drag.setVisible(false); resized(); };
    copyButton.onClick = [this] { juce::SystemClipboard::copyTextToClipboard(ownCode.getText()); };
    pasteButton.onClick = [this]
    {
        const auto pasted = juce::SystemClipboard::getTextFromClipboard().trim();
        lastError.clear();
        if (mode == Mode::join) share.startJoin(pasted);
        else if (mode == Mode::host) share.applyReply(pasted);
    };
    sendButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser>("Send a file", juce::File(), "*", true);
        auto safe = juce::Component::SafePointer<ShareEditor>(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& selection)
            {
                if (safe != nullptr && selection.getResult().existsAsFile()) safe->share.sendFile(selection.getResult());
            });
    };
    addChildComponent(ipBadge);
    ipBadge.setJustificationType(juce::Justification::centred);
    ipBadge.setColour(juce::Label::textColourId, background);
    addChildComponent(roomCode);
    roomCode.setJustificationType(juce::Justification::centred);
    roomCode.setFont(juce::Font(juce::FontOptions(56.0f, juce::Font::bold)));
    roomCode.setColour(juce::Label::textColourId, text);
    addChildComponent(roomEntry);
    roomEntry.setInputRestrictions(8);
    roomEntry.setJustification(juce::Justification::centred);
    roomEntry.setFont(juce::Font(juce::FontOptions(32.0f, juce::Font::bold)));
    roomEntry.setTextToShowWhenEmpty("code", text.withAlpha(0.35f));
    roomEntry.setColour(juce::TextEditor::backgroundColourId, panel);
    roomEntry.setColour(juce::TextEditor::textColourId, text);
    addChildComponent(connectButton);
    connectButton.setColour(juce::TextButton::buttonColourId, accent);
    connectButton.setColour(juce::TextButton::textColourOffId, background);
    connectButton.onClick = [this] { lastError.clear(); share.joinRoom(roomEntry.getText()); };
    roomEntry.onReturnKey = connectButton.onClick;
    if (shortCodes) joinButton.setButtonText("Join: type their code");
    drag.setWantsKeyboardFocus(true);
    addChildComponent(offer);
    offer.onAnswer = [this](bool accepted) { offer.setVisible(false); share.respondToOffer(accepted); };
    setResizable(true, true);
    setResizeLimits(560, 420, 1200, 900);
    setSize(640, 480);
    startTimerHz(10);
    refresh();
}

ShareEditor::~ShareEditor() { stopTimer(); }

void ShareEditor::paint(juce::Graphics& g) { g.fillAll(background); }

void ShareEditor::resized()
{
    offer.setBounds(getLocalBounds());
    auto area = getLocalBounds().reduced(12);
    auto row = area.removeFromTop(32);
    hostButton.setBounds(row.removeFromLeft(190));
    row.removeFromLeft(8);
    joinButton.setBounds(row.removeFromLeft(190));
    resetButton.setBounds(row.removeFromRight(80));
    area.removeFromTop(8);
    step.setBounds(area.removeFromTop(44));
    auto codeRow = area.removeFromTop(112);
    roomCode.setBounds(codeRow);
    auto entry = codeRow.withSizeKeepingCentre(360, 56);
    connectButton.setBounds(entry.removeFromRight(130));
    roomEntry.setBounds(entry.withTrimmedRight(10));
    auto buttons = codeRow.removeFromRight(130);
    ownCode.setBounds(codeRow);
    copyButton.setBounds(buttons.removeFromTop(32).withTrimmedLeft(8));
    pasteButton.setBounds(buttons.removeFromTop(40).withTrimmedLeft(8).withTrimmedTop(8));
    area.removeFromTop(8);
    status.setBounds(area.removeFromTop(26));
    auto sendRow = area.removeFromTop(32);
    sendButton.setBounds(sendRow.removeFromLeft(150));
    ipBadge.setBounds(sendRow.removeFromRight(230).reduced(0, 4));
    area.removeFromTop(8);
    bar.setBounds(area.removeFromTop(22));
    area.removeFromTop(8);
    received.setBounds(area.removeFromTop(26));
    if (drag.isVisible()) drag.setBounds(area.removeFromTop(44).reduced(0, 4));
}

void ShareEditor::refresh()
{
    const auto s = share.snapshot();
    if (s.error.isNotEmpty()) lastError = s.error;

    juce::String instruction;
    if (s.open) instruction = "Connected. Send a file, or drop one here. Files you receive are saved in " + ShareProcessor::receiveFolder().getFullPathName() + ".";
    else if (mode == Mode::none) instruction = "Host creates a code, the other person joins with it, and the reply code they get is sent back to the host.";
    else if (mode == Mode::host) instruction = s.code.isEmpty() ? "Creating your code." : "Send this code to the other person. When they send a reply code back, copy it and press Paste reply code.";
    else instruction = s.code.isEmpty() ? "Copy the code the host sent you, then press Paste code and connect." : "Send this reply code back to the host. The connection opens when they paste it.";
    step.setText(instruction, juce::dontSendNotification);

    ownCode.setText(s.code, false);
    copyButton.setEnabled(s.code.isNotEmpty());
    pasteButton.setButtonText(mode == Mode::join ? "Paste code and connect" : "Paste reply code");
    pasteButton.setEnabled(!s.open && (mode == Mode::join || (mode == Mode::host && s.code.isNotEmpty())));
    hostButton.setEnabled(!s.open);
    joinButton.setEnabled(!s.open);
    sendButton.setEnabled(s.open);

    if (lastError.isNotEmpty())
    {
        status.setText(lastError, juce::dontSendNotification);
        status.setColour(juce::Label::textColourId, danger);
    }
    else
    {
        status.setText(s.open && s.status.isEmpty() ? "Connected directly" : s.status, juce::dontSendNotification);
        status.setColour(juce::Label::textColourId, text);
    }

    if (s.open && s.offerName.isNotEmpty()) offer.show(s.offerName, s.offerSize);
    else offer.setVisible(false);

    const bool useRooms = shortCodes && !(mode == Mode::host && s.serverFailed);
    ownCode.setVisible(!useRooms);
    copyButton.setVisible(!useRooms);
    pasteButton.setVisible(!useRooms);
    roomCode.setVisible(useRooms && mode == Mode::host && !s.open);
    roomCode.setText(s.room.isEmpty() ? juce::String("......") : s.room, juce::dontSendNotification);
    roomEntry.setVisible(useRooms && mode == Mode::join && !s.open);
    connectButton.setVisible(roomEntry.isVisible());
    if (useRooms && !s.open)
        step.setText(mode == Mode::none ? "One of you presses Host and reads the code out. The other presses Join and types it."
                     : mode == Mode::host ? "Tell them this code. It works once, for ten minutes."
                                          : "Type the code they tell you, then press Connect.", juce::dontSendNotification);

    ipBadge.setVisible(s.peerKnown);
    const bool linkIPv6 = s.open && s.route.endsWith("IPv6");
    ipBadge.setText(s.open ? (linkIPv6 ? "Linked over IPv6" : s.peerHasIPv6 ? "Linked over IPv4 (they have IPv6)" : "Linked over IPv4")
                           : (s.peerHasIPv6 ? "They have IPv6" : "They have no IPv6"), juce::dontSendNotification);
    ipBadge.setColour(juce::Label::backgroundColourId, linkIPv6 || (!s.open && s.peerHasIPv6) ? juce::Colour(0xff3fb950) : juce::Colour(0xff8b949e));

    progress = s.total > 0 ? (double) s.done / (double) s.total : 0.0;
    received.setText(s.total > 0 && s.done < s.total
        ? juce::String(s.sending ? "Sending " : "Receiving ") + s.name + "  " + sizeText(s.done) + " of " + sizeText(s.total)
        : juce::String(), juce::dontSendNotification);

    if (s.receivedPath.isNotEmpty() && s.receivedPath != lastReceived)
    {
        lastReceived = s.receivedPath;
        drag.staged = juce::File(lastReceived);
        drag.setButtonText("DRAG TO TRACK: " + drag.staged.getFileName());
        drag.setVisible(true);
        resized();
    }
}

void ShareEditor::timerCallback() { refresh(); }

void ShareEditor::filesDropped(const juce::StringArray& paths, int, int)
{
    if (!share.snapshot().open) return;
    for (const auto& path : paths) if (juce::File(path).existsAsFile()) share.sendFile(juce::File(path));
}
