#include "PluginEditor.h"

namespace
{
const juce::Colour background(0xff0d1117), panel(0xff161b22), text(0xffe6edf3), accent(0xff58a6ff), danger(0xfff85149);

juce::String sizeText(uint64_t bytes)
{
    return bytes >= (1ull << 30) ? juce::String((double) bytes / (1 << 30), 2) + " GiB"
                                 : juce::String((double) bytes / (1 << 20), 1) + " MiB";
}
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

    hostButton.onClick = [this] { mode = Mode::host; share.startHost(); };
    joinButton.onClick = [this] { mode = Mode::join; share.endSession(); lastError.clear(); };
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
    drag.setWantsKeyboardFocus(true);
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
    auto area = getLocalBounds().reduced(12);
    auto row = area.removeFromTop(32);
    hostButton.setBounds(row.removeFromLeft(190));
    row.removeFromLeft(8);
    joinButton.setBounds(row.removeFromLeft(190));
    resetButton.setBounds(row.removeFromRight(80));
    area.removeFromTop(8);
    step.setBounds(area.removeFromTop(44));
    auto codeRow = area.removeFromTop(112);
    auto buttons = codeRow.removeFromRight(130);
    ownCode.setBounds(codeRow);
    copyButton.setBounds(buttons.removeFromTop(32).withTrimmedLeft(8));
    pasteButton.setBounds(buttons.removeFromTop(40).withTrimmedLeft(8).withTrimmedTop(8));
    area.removeFromTop(8);
    status.setBounds(area.removeFromTop(26));
    auto sendRow = area.removeFromTop(32);
    sendButton.setBounds(sendRow.removeFromLeft(150));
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
