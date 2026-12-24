#include "PluginEditor.h"

namespace
{
const juce::Colour background(0xff0d1117), panel(0xff21262d), text(0xffe6edf3), muted(0xff9da7b3), accent(0xff58a6ff), danger(0xfff85149),
    good(0xff3fb950), warning(0xffd29922);

void colour(juce::TextButton& button, juce::Colour fill, juce::Colour label = text)
{
    button.setColour(juce::TextButton::buttonColourId, fill);
    button.setColour(juce::TextButton::textColourOffId, label);
}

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
    forLive = false;
    title = "They want to send you a file";
    name = fileName;
    extension = fileName.fromLastOccurrenceOf(".", false, false);
    if (extension == fileName) extension = {};
    detail = typeText(extension) + "  -  " + sizeText(size);
    setVisible(true);
    toFront(false);
    repaint();
}

void ShareEditor::OfferPanel::showLive()
{
    forLive = true;
    title = "They want you to hear their audio";
    name = "Live audio and recordings";
    extension = "wav";
    detail = "Recordings also arrive as WAV files";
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
    g.drawText(title, area.removeFromTop(22), juce::Justification::centred);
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
    const auto style = [this](juce::Label& label, float size, juce::Colour ink, bool bold = false)
    {
        addChildComponent(label);
        label.setFont(juce::Font(juce::FontOptions(size, bold ? juce::Font::bold : juce::Font::plain)));
        label.setColour(juce::Label::textColourId, ink);
        label.setJustificationType(juce::Justification::topLeft);
        label.setBorderSize({});
        label.setMinimumHorizontalScale(1.0f);
    };
    style(headline, 24.0f, text, true);
    style(detail, 15.0f, muted);
    style(roomCode, 56.0f, text, true);
    style(transferText, 14.0f, text);
    style(receivedHeading, 14.0f, muted);
    style(notice, 14.0f, muted);
    headline.setVisible(true);
    detail.setVisible(true);
    notice.setVisible(true);
    receivedHeading.setText("Received. Drag a file onto a track.", juce::dontSendNotification);

    for (auto* button : {&startButton, &joinButton, &reconnectButton, &endButton, &connectButton, &copyButton, &pasteButton,
                         &sendButton, &liveButton, &recordButton, &listenButton, &updateButton})
    {
        addChildComponent(*button);
        colour(*button, panel);
    }
    colour(connectButton, accent, background);
    colour(sendButton, accent, background);
    colour(updateButton, accent, background);
    for (auto& handle : drags) { addChildComponent(handle); colour(handle, panel); }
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
    roomEntry.setFont(juce::Font(juce::FontOptions(32.0f, juce::Font::bold)));
    roomEntry.setTextToShowWhenEmpty("code", text.withAlpha(0.35f));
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
        if (offer.forLive) share.respondToLive(accepted); else share.respondToOffer(accepted);
    };
    setResizable(true, true);
    setResizeLimits(560, 420, 1200, 900);
    setSize(640, 480);
    startTimerHz(10);
    refresh();
}

ShareEditor::~ShareEditor() { stopTimer(); }

void ShareEditor::paint(juce::Graphics& g)
{
    g.fillAll(background);
    if (tone.isTransparent()) return;
    g.setColour(tone);
    g.fillEllipse(dot.toFloat());
}

// Hidden controls take no room, so each state is laid out from the top with only what it uses.
void ShareEditor::resized()
{
    offer.setBounds(getLocalBounds());
    auto area = getLocalBounds().reduced(20);
    auto bottom = area.removeFromBottom(36);
    if (updateButton.isVisible()) updateButton.setBounds(bottom.removeFromRight(160).withTrimmedLeft(10));
    notice.setBounds(bottom);

    auto top = area.removeFromTop(32);
    if (endButton.isVisible()) endButton.setBounds(top.removeFromRight(110));
    if (! tone.isTransparent())
    {
        dot = top.removeFromLeft(12).withSizeKeepingCentre(12, 12);
        top.removeFromLeft(10);
    }
    headline.setBounds(top.withTrimmedTop(3));
    area.removeFromTop(8);
    detail.setBounds(area.removeFromTop(40));
    area.removeFromTop(12);

    for (auto* choice : {&reconnectButton, &startButton, &joinButton})
        if (choice->isVisible())
        {
            choice->setBounds(area.removeFromTop(44).removeFromLeft(320));
            area.removeFromTop(10);
        }

    if (roomCode.isVisible())
    {
        roomCode.setBounds(area.removeFromTop(68));
        if (copyButton.isVisible()) copyButton.setBounds(area.removeFromTop(32).removeFromLeft(130));
    }
    else if (roomEntry.isVisible())
    {
        auto entry = area.removeFromTop(56).removeFromLeft(360);
        connectButton.setBounds(entry.removeFromRight(130));
        roomEntry.setBounds(entry.withTrimmedRight(10));
    }
    else if (ownCode.isVisible())
    {
        auto row = area.removeFromTop(112);
        auto buttons = row.removeFromRight(130).withTrimmedLeft(8);
        ownCode.setBounds(row);
        copyButton.setBounds(buttons.removeFromTop(32));
        if (pasteButton.isVisible()) pasteButton.setBounds(buttons.removeFromTop(40).withTrimmedTop(8));
        area.removeFromTop(12);
    }
    else if (pasteButton.isVisible()) pasteButton.setBounds(area.removeFromTop(44).removeFromLeft(320));

    juce::Array<juce::Component*> actions;
    for (auto* action : {&sendButton, &liveButton, &recordButton, &listenButton})
        if (action->isVisible()) actions.add(action);
    if (! actions.isEmpty())
    {
        auto row = area.removeFromTop(40);
        const int width = juce::jmin(160, (row.getWidth() - 8 * (actions.size() - 1)) / actions.size());
        for (auto* action : actions) { action->setBounds(row.removeFromLeft(width)); row.removeFromLeft(8); }
    }

    if (bar.isVisible())
    {
        area.removeFromTop(14);
        transferText.setBounds(area.removeFromTop(20));
        bar.setBounds(area.removeFromTop(18));
    }
    if (receivedHeading.isVisible())
    {
        area.removeFromTop(16);
        receivedHeading.setBounds(area.removeFromTop(22));
        for (auto& handle : drags)
            if (handle.isVisible()) handle.setBounds(area.removeFromTop(area.getHeight() >= 34 ? 34 : 0).reduced(0, 3));
    }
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
    const bool readingOut = exchanging && ! longCode && s.hosting && s.phase == Phase::awaitingReply;
    const juce::String slow = ! s.slow ? juce::String()
        : s.peerKnown && ! s.peerHasIPv6 ? "Still trying. Their network has no IPv6, so it depends on their router."
                                         : "Still trying. Both of you need IPv6, or routers that allow a direct connection.";

    juce::String title, instruction;
    if (s.open)
    {
        title = "Connected";
        instruction = s.live ? (! s.theyAccept ? "Waiting for them to accept your audio."
                               : s.theyHear ? "They are hearing your audio."
                               : s.cannotReport ? "Your audio is reaching them. Their version cannot confirm that it plays."
                                                : "They accepted. Nothing is playing on their side.")
                    : s.recording ? "Recording. They get the take when you stop."
                    : s.listening ? (s.hearing ? "You are hearing their audio." : "You accepted. Nothing of theirs is playing.")
                                  : "Send a file, or drop one on this window.";
        if (s.route.startsWith("Connected directly"))
            instruction << "\n" << s.route.replace("Connected directly", "Direct link") << ".";
    }
    else if (lost)
    {
        title = s.theyLeft ? "They disconnected" : "Reconnecting";
        instruction = slow.isNotEmpty() ? slow : juce::String("Waiting for them to come back. Leave this open; no code is needed.");
    }
    else if (readingOut)
    {
        title = s.room.isEmpty() ? "Getting a code" : "Read them this code";
        instruction = "It works once, for ten minutes. You connect as soon as they enter it.";
    }
    else if (longCode && s.hosting && s.phase == Phase::awaitingReply)
    {
        title = s.code.isEmpty() ? "Creating a code" : "Send them this code";
        instruction = "Then copy the code they send back and press Paste reply.";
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
                                 : "Copy the code they sent you, then press Paste code.";
    }
    else
    {
        title = "DAW Share";
        instruction = s.canReconnect ? "Reconnect to the last person, or start again."
                                     : "One of you starts a session and reads out the code. The other joins with it.";
    }
    headline.setText(title, juce::dontSendNotification);
    detail.setText(instruction, juce::dontSendNotification);

    const auto dotColour = s.open ? good : idle && ! s.lookingUp ? juce::Colours::transparentBlack : warning;
    if (dotColour != tone) { tone = dotColour; repaint(); }

    startButton.setVisible(choosing);
    joinButton.setVisible(choosing);
    reconnectButton.setVisible(choosing && s.canReconnect);
    colour(startButton, s.canReconnect ? panel : accent, s.canReconnect ? text : background);
    colour(reconnectButton, accent, background);
    endButton.setVisible(! choosing);
    endButton.setButtonText(entering ? "Back" : s.open ? "Disconnect" : lost ? "Stop" : "Cancel");

    roomEntry.setVisible(entering && shortCodes);
    connectButton.setVisible(roomEntry.isVisible());
    roomCode.setVisible(readingOut);
    roomCode.setText(s.room.isEmpty() ? juce::String("......") : s.room, juce::dontSendNotification);
    ownCode.setVisible(longCode && s.code.isNotEmpty());
    if (ownCode.getText() != s.code) ownCode.setText(s.code, false);
    copyButton.setVisible(ownCode.isVisible() || (readingOut && s.room.isNotEmpty()));
    copyButton.setButtonText(juce::Time::getMillisecondCounter() < copiedUntil ? "Copied" : "Copy code");
    pasteButton.setVisible((entering && ! shortCodes) || (longCode && s.hosting && s.code.isNotEmpty()));
    pasteButton.setButtonText(entering ? "Paste code" : "Paste reply");

    const bool canCapture = s.open || lost;
    sendButton.setVisible(s.open);
    liveButton.setVisible(share.canStream && (canCapture || s.live));
    liveButton.setEnabled(s.live || ! s.recording);
    liveButton.setButtonText(s.live ? "Stop live" : "Go live");
    colour(liveButton, s.live ? danger : panel);
    recordButton.setVisible(share.canStream && (canCapture || s.recording));
    recordButton.setEnabled(s.recording || ! s.live);
    const int seconds = (int) s.takeSeconds;
    recordButton.setButtonText(s.recording ? "Stop and send  " + juce::String(seconds / 60) + ":" + juce::String(seconds % 60).paddedLeft('0', 2)
                                           : juce::String("Record"));
    colour(recordButton, s.recording ? danger : panel);
    listenButton.setVisible(s.open && s.listening);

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
    else if (s.liveDropping && (s.theyHear || s.cannotReport)) { message = "Their connection is slow; parts play at preview quality."; ink = warning; }
    else if (s.error.isNotEmpty()) { message = s.error; ink = danger; }
    else if (s.ownOutput) message = "DAW stopped: playing on default output.";
    else if (message.isEmpty() && s.peerOlder)
        message = "They have an older DAW Share" + (s.peerVersion.isEmpty() ? juce::String() : " (" + s.peerVersion + ")") + ". Ask them to update.";

    updates->check();
    auto release = updates->available();
    if (release.version.isEmpty() && Updates::isNewer(s.peerVersion, DAW_SHARE_VERSION)) release = {s.peerVersion, Updates::page()};
    updateLink = release.installer;
    updateButton.setVisible(release.version.isNotEmpty());
    updateButton.setButtonText("Update to " + release.version);
    if (message.isEmpty() && updateOpened) message = "Run the installer, then restart your DAW.";
    else if (message.isEmpty() && release.version.isNotEmpty()) message = "You have " + juce::String(DAW_SHARE_VERSION) + ". A newer version is out.";
    else if (message.isEmpty() && extraCopy.isNotEmpty()) message = "A second copy is installed, and your DAW may load the old one: " + extraCopy;
    if (s.takesWaiting > 0)
        message << (message.isEmpty() ? "" : "  -  ") << s.takesWaiting << (s.takesWaiting == 1 ? " take waiting to be sent" : " takes waiting to be sent");
    notice.setText(message, juce::dontSendNotification);
    notice.setColour(juce::Label::textColourId, ink);

    if (s.open && s.offerName.isNotEmpty()) offer.show(s.offerName, s.offerSize);
    else if (s.open && s.liveOffered) offer.showLive();
    else offer.setVisible(false);

    resized();
}

void ShareEditor::timerCallback() { refresh(); }

void ShareEditor::filesDropped(const juce::StringArray& paths, int, int)
{
    if (!share.snapshot().open) return;
    share.dismissMessage();
    for (const auto& path : paths) if (juce::File(path).existsAsFile()) share.sendFile(juce::File(path));
}
