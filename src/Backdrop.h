#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// What lies behind the glass: near-black with two wide, soft lights and almost no colour. It is computed at low resolution
// when the window changes size, kept as one opaque picture, and costs a single image copy to draw. A second, blurred copy
// is what glass shows of it.
class Backdrop final
{
public:
    void setSize(int width, int height);
    const juce::Image& picture() const { return sharp; }
    const juce::Image& frosted() const { return soft; }
private:
    void develop(const std::vector<float>& field, int columns, int rows); // red, green, blue
    int width = 0, height = 0;
    juce::Image sharp, soft;
};
