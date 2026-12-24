#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Colours, type and sizes shared by the parts of the window.
namespace style
{
// Text on every fill has a contrast of at least 4.5 to 1.
inline const juce::Colour background(0xff1e1e20), panel(0xff3a3a3c), raised(0xff2a2a2c), text(0xfff5f5f7), muted(0xffaeaeb2), accent(0xff0071e3),
    onFill(0xffffffff), stopping(0xffd70015), danger(0xffff6961), good(0xff30d158), warning(0xffffb340), hairline(0x1fffffff), link(0xff7cc0ff);
constexpr float corner = 6.0f;
constexpr int margin = 20, controlHeight = 30;

inline juce::Font face(float points, bool bold = false)
{
    return juce::Font(juce::FontOptions(juce::Font::getSystemUIFontName(), points, bold ? juce::Font::bold : juce::Font::plain).withPointHeight(points));
}

inline void colour(juce::TextButton& button, juce::Colour fill, juce::Colour label = text)
{
    button.setColour(juce::TextButton::buttonColourId, fill);
    button.setColour(juce::TextButton::textColourOffId, label);
}

// The one button of a view that most people press next.
inline void prominent(juce::TextButton& button, bool is)
{
    colour(button, is ? accent : panel, is ? onFill : text);
    button.getProperties().set("prominent", is);
}
}
