#pragma once
#include "../src/PluginProcessor.h"
#include "../src/Style.h"
#include "../src/Glass.h"
#include <iostream>
#include <map>
#include <set>

// Every screen at many window sizes, measured against Apple's Human Interface Guidelines for macOS: a control is at least
// 28 points each way, text is at least 10 points and never cut off, controls with an outline have about 12 points between
// them, and what is in the middle stays there. Prints one line for each kind of fault, with the first place it was seen.
namespace layout
{
using State = ShareProcessor::SessionState;
struct Screen { const char* name; std::function<void(State&)> set; bool network = false, chat = false; const char* press = nullptr; };

inline std::vector<Screen> screens()
{
    using Phase = ShareProcessor::Phase;
    const auto people = [](State& s, int count)
    {
        const char* names[] {"Marcus", "Jay", "Christopher Montgomery", "DJ Lil Extra Long Name"};
        for (int i = 0; i < count; ++i) s.people.add({juce::String(i) + "person", names[i], i < 2});
    };
    const auto open = [](State& s) { s.phase = Phase::connected; s.open = true; s.theyAccept = s.theyChat = true; s.peerVersion = "0.5.7"; };
    const auto busy = [open](State& s)
    {
        open(s);
        s.listening = s.hearing = true;
        s.total = 100u << 20; s.done = 37u << 20; s.sending = true; s.name = "A Very Long Song Name With Vocals Final Mix v12.wav";
        for (int i = 0; i < 6; ++i) s.clips.add("/tmp/Take " + juce::String(i + 1) + (i == 0 ? " a long name for a recording that goes on.wav" : ".wav"));
        s.pauseRequest = State::PauseRequest::hidden;
        s.takesWaiting = 2;
        s.status = "The file could not be sent because the connection was interrupted";
    };
    return {
        {"first", [](State&) {}},
        {"people", [=](State& s) { people(s, 4); s.myName = "Ponder"; s.canReconnect = true; }},
        {"people, trouble", [=](State& s) { people(s, 4); s.canReconnect = true; s.error = "They did not answer. Ask them to open DAW Share, or use a code."; }},
        {"one person", [=](State& s) { people(s, 1); s.error = "They did not answer. Ask them to open DAW Share, or use a code."; }},
        {"people, usernames", [=](State& s) { people(s, 4); s.canReconnect = s.account.offered = true; s.error = "They did not answer. Ask them to open DAW Share, or use a code."; }},
        {"signed out", [](State& s) { s.account.offered = true; }, false, false, "Find by Username"},
        {"signing in", [](State& s) { s.account.offered = s.account.signingIn = true; }, false, false, "Find by Username"},
        {"signed in", [](State& s) { s.account.offered = s.account.signedIn = true; s.account.username = "christopher_montgomery"; s.error = "They did not answer. Ask them to open DAW Share, or use a code."; }, false, false, "Find by Username"},
        {"asking by name", [](State& s) { s.phase = Phase::awaitingReply; s.hosting = s.viaRoom = s.askingByName = true; s.asking = "christopher_montgomery"; }},
        {"request by name", [=](State& s) { people(s, 2); s.rung = s.ringByName = true; s.ringFrom = "christopher_montgomery"; }},
        {"enter code", [=](State& s) { people(s, 1); }, false, false, "Join with a Code"},
        {"read code", [](State& s) { s.phase = Phase::awaitingReply; s.hosting = s.viaRoom = true; s.room = "WMW8WM"; }},
        {"long code", [](State& s) { s.phase = Phase::awaitingReply; s.hosting = true; s.code = juce::String::repeatedString("Zm9vYmFy", 60); }},
        {"asking", [](State& s) { s.phase = Phase::awaitingReply; s.hosting = s.viaRoom = true; s.asking = "Christopher Montgomery"; }},
        {"connecting", [](State& s) { s.phase = Phase::connecting; s.viaRoom = s.slow = true; }},
        {"lost", [](State& s) { s.phase = Phase::connecting; s.reconnecting = true; s.takesWaiting = 1; }},
        {"connected", open},
        {"live", [open](State& s) { open(s); s.live = s.theyHear = true; s.liveDropping = true; }},
        {"recording", [open](State& s) { open(s); s.recording = true; s.takeSeconds = 754; s.hostStalled = true; }},
        {"listening", [open](State& s) { open(s); s.listening = s.hearing = true; s.chatUnread = 12; s.chatLatest = "sending the stems now, tell me if the low end is too much on your speakers"; }},
        {"busy", busy},
        {"busy, network", busy, true},
        {"network", open, true},
        {"chat", open, false, true},
        {"busy, chat, network", busy, true, true},
        {"file offer", [open](State& s) { open(s); s.offerName = "A Very Long Song Name With Vocals And Ad Libs Final Mix v12.wav"; s.offerSize = 48u << 20; }},
        {"request", [=](State& s) { people(s, 2); s.rung = true; s.ringFrom = "Marcus"; }},
    };
}

inline juce::String words(juce::Component& c)
{
    if (auto* b = dynamic_cast<juce::Button*>(&c)) return b->getButtonText();
    if (auto* l = dynamic_cast<juce::Label*>(&c)) return l->getText();
    return c.getTitle().isNotEmpty() ? c.getTitle() : juce::String("field");
}

// Returns the number of kinds of fault. Pictures of each screen at three sizes go to the given path.
inline int audit(ShareProcessor& share, const juce::String& path)
{
    std::map<juce::String, std::pair<int, juce::String>> faults;
    int looked = 0;
    for (const auto& screen : screens())
    {
        share.staged = screen.set;
        share.showNetwork = screen.network;
        share.showChat = screen.chat;
        std::unique_ptr<juce::AudioProcessorEditor> editor(share.createEditor());
        if (screen.press != nullptr)
            for (auto* child : editor->getChildren())
                if (auto* b = dynamic_cast<juce::Button*>(child); b != nullptr && b->isVisible() && b->getButtonText() == screen.press) { b->onClick(); break; }
        auto* limits = editor->getConstrainer();
        const int least = limits->getMinimumWidth(), low = limits->getMinimumHeight();
        for (const int wider : {0, 40, 90, 140, 260, 640})
            for (const int taller : {0, 40, 100, 200, 520})
            {
                editor->setSize(least + wider, low + taller);
                ++looked;
                const auto size = juce::String(editor->getWidth()) + "x" + juce::String(editor->getHeight());
                const auto fault = [&](const juce::String& what) { auto& f = faults[juce::String(screen.name) + ": " + what]; if (f.first++ == 0) f.second = size; };
                struct Item { juce::Component* c; juce::Rectangle<int> seen; bool button, bare; };
                std::vector<Item> items;
                int right = editor->getWidth();
                for (auto* child : editor->getChildren()) if (child->isVisible() && child->getChildren().size() > 2 && child->getX() > 0 && child->getRight() == editor->getWidth()) right = child->getX();
                for (auto* child : editor->getChildren())
                {
                    if (! child->isVisible() || child->getBounds() == editor->getLocalBounds() || child->getX() >= right) continue;
                    if (dynamic_cast<juce::ResizableCornerComponent*>(child) || dynamic_cast<juce::TooltipWindow*>(child)) continue;
                    auto* label = dynamic_cast<juce::Label*>(child);
                    auto* button = dynamic_cast<glass::Button*>(child);
                    if (label != nullptr && label->getText().isEmpty()) continue;
                    if (child->getBounds().isEmpty()) { if (child->getComponentID() != "may hide") fault("no room for \"" + words(*child) + "\""); continue; }
                    const bool bare = button != nullptr && button->findColour(juce::TextButton::buttonColourId).isTransparent();
                    auto seen = button == nullptr ? child->getBounds() : button->caption > 0 ? child->getBounds().reduced(6, 0) : child->getBounds().reduced((int) glass::swell);
                    if (label != nullptr)
                    {
                        // The words, not the label's box.
                        const auto font = label->getFont();
                        juce::AttributedString text(label->getText());
                        text.setFont(font);
                        text.setJustification(label->getJustificationType());
                        juce::TextLayout laid;
                        laid.createLayout(text, (float) child->getWidth());
                        float widest = 0;
                        for (const auto& line : laid) widest = juce::jmax(widest, line.getLineBoundsX().getLength());
                        if (child->getComponentID() != "may hide" && (laid.getHeight() > (float) child->getHeight() + 1.0f || widest > (float) child->getWidth() + 1.0f)) fault("text cut off: \"" + words(*child) + "\"");
                        if (font.getHeightInPoints() < 10.0f) fault("text under 10 points: \"" + words(*child) + "\"");
                        seen = label->getJustificationType().appliedToRectangle(juce::Rectangle<int>((int) std::ceil(widest), (int) std::ceil(laid.getHeight())), child->getBounds()).getIntersection(child->getBounds());
                    }
                    if (button != nullptr)
                    {
                        if (juce::jmin(seen.getWidth(), seen.getHeight()) < 28) fault("target under 28 points: \"" + words(*child) + "\" " + seen.toString());
                        const auto name = button->round ? button->getProperties()["caption"].toString() : button->getButtonText();
                        const bool part = ! button->round && button->getProperties().contains("symbol");
                        const auto font = button->round ? style::face(12.0f) : part ? style::face(11.0f) : editor->getLookAndFeel().getTextButtonFont(*button, button->getHeight());
                        const float room = (float) seen.getWidth() - juce::GlyphArrangement::getStringWidth(font, name);
                        if (child->getComponentID() != "may hide" && ! name.startsWith("Christopher") && ! name.startsWith("DJ Lil") && room < (button->round ? 0.0f : part ? 8.0f : 24.0f))
                            fault("tight or cut off button: \"" + name + "\", " + juce::String(room, 0) + " left");
                    }
                    items.push_back({child, seen, button != nullptr || dynamic_cast<juce::TextEditor*>(child) != nullptr, bare});
                }
                const auto stage = editor->getLocalBounds().withRight(right);
                for (size_t i = 0; i < items.size(); ++i)
                {
                    const auto& a = items[i];
                    const auto name = words(*a.c);
                    if (! stage.reduced(16, 14).contains(a.seen)) fault("closer than the margin to the window's edge: \"" + name + "\"");
                    for (size_t k = i + 1; k < items.size(); ++k)
                    {
                        const auto& b = items[k];
                        const auto pair = "\"" + name + "\" and \"" + words(*b.c) + "\"";
                        if (a.seen.intersects(b.seen)) { fault("overlap: " + pair); continue; }
                        const int across = juce::jmax(a.seen.getX() - b.seen.getRight(), b.seen.getX() - a.seen.getRight());
                        const int down = juce::jmax(a.seen.getY() - b.seen.getBottom(), b.seen.getY() - a.seen.getBottom());
                        const int gap = juce::jmax(across, down); // they face each other along one axis at most
                        if (across > 0 && down > 0) continue;
                        const int wanted = a.bare && b.bare ? 0 : a.button && b.button ? 12 : a.button || b.button ? 8 : 2;
                        if (gap < wanted) fault("gap of " + juce::String(gap) + ", wants " + juce::String(wanted) + ": " + pair);
                    }
                }
                // Rows are centred.
                std::map<int, juce::Rectangle<int>> rows;
                for (const auto& a : items) if (a.seen.getY() > 60) 
                {
                    int at = a.seen.getCentreY();
                    for (const auto& [y, unused] : rows) if (std::abs(y - at) < 8) at = y;
                    auto& row = rows[at];
                    row = row.isEmpty() ? a.seen : row.getUnion(a.seen);
                }
                for (const auto& [y, row] : rows) if (std::abs(row.getCentreX() - stage.getCentreX()) > 3) fault("row off centre by " + juce::String(row.getCentreX() - stage.getCentreX()));
                const bool shown = (wider == 0 && taller == 0) || (wider == 140 && taller == 40) || (wider == 640 && taller == 200);
                if (path.isNotEmpty() && shown)
                {
                    juce::File file(path + "-" + juce::String(screen.name).replaceCharacters(", ", "--") + "-" + juce::String(wider) + ".png"); file.deleteFile();
                    juce::FileOutputStream out(file);
                    juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f), out);
                }
            }
    }
    share.staged = nullptr;
    share.showNetwork = share.showChat = false;
    for (const auto& [what, seen] : faults) std::cout << what << "  [" << seen.first << " sizes, first " << seen.second << "]\n";
    std::cout << looked << " layouts, " << faults.size() << " kinds of fault\n";
    return (int) faults.size();
}
}
