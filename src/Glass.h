#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// The material of the controls. At rest a control is a flat shape with a lit rim, drawn as vectors. Only while it is
// pressed is it a lens over what lies behind it, so nothing here costs anything while nobody touches the window.
namespace glass
{
// A component that can draw what lies behind its controls, without the controls.
class Surface
{
public:
    virtual ~Surface() = default;
    virtual void paintBehind(juce::Graphics&) = 0;
};

constexpr float swell = 2.0f; // how far inside its bounds a control rests, and so how much it can grow

void shape(juce::Graphics&, juce::Rectangle<float> area, float radius, juce::Colour fill);
void shadow(juce::Graphics&, juce::Rectangle<float> area, float radius);

class Button : public juce::TextButton, private juce::Timer
{
public:
    using juce::TextButton::TextButton;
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
