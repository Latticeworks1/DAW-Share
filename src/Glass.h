#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// The material of the controls. At rest its middle is flat and its edge is a bevel that bends what lies behind it,
// reflects the room and parts the colours a little. That edge is computed once for each shape and kept, so painting again
// costs an image copy. While a control is pressed the whole of it is a lens.
namespace glass
{
// A component that can draw what lies behind its controls, without the controls.
class Surface
{
public:
    virtual ~Surface() = default;
    virtual void paintBehind(juce::Graphics&) = 0;
    virtual juce::Image frosted() const { return {}; } // a small, blurred picture of the whole surface, if it has one
};

constexpr float swell = 2.0f; // how far inside its bounds a control rests, and so how much it can grow

void shape(juce::Graphics&, juce::Rectangle<float> area, float radius, juce::Colour fill,
           const juce::Image& behind = {}, juce::Rectangle<float> window = {});
// `behind` is what the edge bends, drawn over `window`; without it the edge only reflects.
// The same, with what lies behind the component showing through it, blurred.
void pane(juce::Graphics&, const juce::Component&, juce::Rectangle<float> area, float radius, juce::Colour fill);
void shadow(juce::Graphics&, juce::Rectangle<float> area, float radius);

class Button : public juce::TextButton, private juce::Timer
{
public:
    // A click does not leave the keyboard's focus ring behind; the Tab key still shows it.
    explicit Button(const juce::String& words = {}) : TextButton(words) { setMouseClickGrabsKeyboardFocus(false); }
    int caption = 0;      // height kept below a round control for its name; 0 for a pill
    bool round = false;
    juce::Rectangle<int> face() const; // the part that is glass
    float pressed() const { return amount; } // 0 at rest, 1 when fully pressed
    void paintLens(juce::Graphics&, juce::Colour tint);
protected:
    void buttonStateChanged() override;
private:
    void timerCallback() override;
    juce::Image behind;   // kept from the start of a press to its end
    float behindScale = 0.0f, amount = 0.0f;
    juce::uint32 steppedAt = 0;
};
}
