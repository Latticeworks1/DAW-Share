#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Colours, type and sizes shared by the parts of the window.
namespace style
{
// Everything is clear glass and white text. Red means live or recording, or a problem; green means that somebody is there.
inline const juce::Colour background(0xff0e0f12), panel(0xff34343c), raised(0xff1b1a22), control(0x14ffffff), text(0xfff7f7fa), muted(0xffc3c2cd), accent(0x3dffffff),
    onFill(0xffffffff), light(0x3dffffff), stopping(0xffd70030), danger(0xffff8a85), good(0xff3ddc84), warning(0xffffc766),
    hairline(0x24ffffff), link(0xff9cc8ff);
constexpr float card = 16.0f;
// Distances between what is seen: parts of one thing, things of one group with an outline, and separate groups.
constexpr int margin = 20, close = 4, gap = 12, apart = 24, controlHeight = 36, barHeight = 64;

inline juce::Font face(float points, bool bold = false)
{
    return juce::Font(juce::FontOptions(juce::Font::getSystemUIFontName(), points, bold ? juce::Font::bold : juce::Font::plain).withPointHeight(points));
}

// The height of words when they are wrapped to a width, up to a number of lines.
inline int height(const juce::String& words, const juce::Font& font, int width, int lines)
{
    if (words.isEmpty() || width <= 0) return 0;
    juce::AttributedString s(words);
    s.setFont(font);
    juce::TextLayout laid;
    laid.createLayout(s, (float) width);
    return juce::jmin(lines, laid.getNumLines()) * (int) std::ceil(font.getHeight() + 1.0f);
}

// The least width that needs no more lines, so that no word is left alone on the last one.
inline int balanced(const juce::String& words, const juce::Font& font, int width, int lines)
{
    const int high = height(words, font, width, lines);
    while (width > 120 && height(words, font, width - 8, lines + 1) <= high) width -= 8;
    return width;
}

inline int width(const juce::String& words, const juce::Font& font) { return (int) std::ceil(juce::GlyphArrangement::getStringWidth(font, words)); }

inline void colour(juce::TextButton& button, juce::Colour fill, juce::Colour label = text)
{
    button.setColour(juce::TextButton::buttonColourId, fill);
    button.setColour(juce::TextButton::textColourOffId, label);
}

// The one button of a view that most people press next.
inline void prominent(juce::TextButton& button, bool is)
{
    colour(button, is ? light : control, text);
    button.getProperties().set("prominent", is);
}
}
