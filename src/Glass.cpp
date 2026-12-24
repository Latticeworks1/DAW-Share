#include "Glass.h"

namespace
{
constexpr int pad = 14;                       // how far outside itself a lens can see
constexpr float pressSeconds = 0.10f, releaseSeconds = 0.24f;
constexpr double slowestMilliseconds = 8.0;   // half of a frame at 60 per second
int slowFrames = 0;                           // message thread only; after three, controls stay flat until the next launch

float limit(float v) { return juce::jlimit(0.0f, 1.0f, v); }
float smooth(float from, float to, float v) { v = limit((v - from) / (to - from)); return v * v * (3.0f - 2.0f * v); }

// Light falls from the upper left and leaves at the lower right, so those two parts of the rim are lit.
juce::ColourGradient rim(juce::Rectangle<float> area)
{
    const auto white = [](float alpha) { return juce::Colours::white.withAlpha(alpha); };
    const float reach = juce::jmin(area.getWidth(), area.getHeight() * 3.0f);
    juce::ColourGradient light(white(0.34f), area.getCentreX() - reach / 2, area.getY(), white(0.16f), area.getCentreX() + reach / 2, area.getBottom(), false);
    light.addColour(0.35, white(0.09f));
    light.addColour(0.65, white(0.04f));
    return light;
}

// What a pill of convex glass shows of the picture behind it. Near the edge a ray is bent towards the middle, each colour
// by a slightly different amount.
juce::Image refract(const juce::Image& behind, float scale, juce::Colour tint, float amount)
{
    const int edge = juce::roundToInt(pad * scale), width = behind.getWidth() - 2 * edge, height = behind.getHeight() - 2 * edge;
    juce::Image result(juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
    const juce::Image::BitmapData from(behind, juce::Image::BitmapData::readOnly);
    juce::Image::BitmapData to(result, juce::Image::BitmapData::writeOnly);
    const float inset = glass::swell * (1.0f - amount) * scale;
    const float halfWidth = (float) width * 0.5f - inset, halfHeight = (float) height * 0.5f - inset;
    const float radius = juce::jmin(halfWidth, halfHeight);
    const auto sample = [&](float x, float y, int channel)
    {
        x = juce::jlimit(0.0f, (float) from.width - 1.001f, x + (float) edge);
        y = juce::jlimit(0.0f, (float) from.height - 1.001f, y + (float) edge);
        const int column = (int) x, row = (int) y;
        const float u = x - (float) column, v = y - (float) row;
        const auto at = [&](int dx, int dy)
        {
            const auto* pixel = reinterpret_cast<const juce::PixelARGB*>(from.getPixelPointer(column + dx, row + dy));
            return (float) (channel == 0 ? pixel->getRed() : channel == 1 ? pixel->getGreen() : pixel->getBlue());
        };
        return ((at(0, 0) * (1 - u) + at(1, 0) * u) * (1 - v) + (at(0, 1) * (1 - u) + at(1, 1) * u) * v) / 255.0f;
    };
    const float ink[] {tint.getFloatRed(), tint.getFloatGreen(), tint.getFloatBlue()};
    for (int row = 0; row < height; ++row)
        for (int column = 0; column < width; ++column)
        {
            const float x = (float) column + 0.5f - (float) width * 0.5f, y = (float) row + 0.5f - (float) height * 0.5f;
            const float qx = juce::jmax(0.0f, std::abs(x) - (halfWidth - radius)), qy = juce::jmax(0.0f, std::abs(y) - (halfHeight - radius));
            const float length = std::sqrt(qx * qx + qy * qy) + 1.0e-5f, distance = length - radius;
            const float cover = limit(0.5f - distance);
            if (cover <= 0.0f) continue;
            const float nx = std::copysign(qx / length, x), ny = std::copysign(qy / length, y);
            const float out = limit(1.0f + distance / radius);
            const float bend = -out * radius * std::pow(smooth(0.45f, 1.0f, out), 1.4f) * amount;
            const float body = tint.getFloatAlpha() * (1.0f - 0.5f * amount * smooth(0.55f, 1.0f, out));
            const float light = std::abs(ny * 0.9f + nx * 0.43f), shine = 0.10f + (0.24f + 0.5f * amount) * light * light;
            juce::uint8 channels[3];
            for (int c = 0; c < 3; ++c)
            {
                const float spread = (float) (c - 1);
                float value = sample((float) column + nx * bend * (1.0f + 0.05f * spread), (float) row + ny * bend * (1.0f + 0.05f * spread), c);
                value += (ink[c] - value) * body;
                value += (1.0f - value) * 0.07f * amount;
                const float line = smooth(-(1.2f + 1.6f * amount) * scale, -0.3f * scale, distance - spread * 0.25f * scale * amount);
                value += (1.0f - value) * line * shine;
                channels[c] = (juce::uint8) juce::roundToInt(limit(value) * cover * 255.0f);
            }
            reinterpret_cast<juce::PixelARGB*>(to.getPixelPointer(column, row))
                ->setARGB((juce::uint8) juce::roundToInt(cover * 255.0f), channels[0], channels[1], channels[2]);
        }
    return result;
}
}

void glass::shape(juce::Graphics& g, juce::Rectangle<float> area, float radius, juce::Colour fill)
{
    radius = juce::jmin(radius, area.getHeight() * 0.5f, area.getWidth() * 0.5f);
    g.setColour(fill);
    g.fillRoundedRectangle(area, radius);
    g.setGradientFill(rim(area));
    g.drawRoundedRectangle(area.reduced(0.5f), radius - 0.5f, 1.0f);
}

void glass::pane(juce::Graphics& g, const juce::Component& component, juce::Rectangle<float> area, float radius, juce::Colour fill)
{
    radius = juce::jmin(radius, area.getHeight() * 0.5f, area.getWidth() * 0.5f);
    for (auto* parent = component.getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
        if (auto* surface = dynamic_cast<Surface*>(parent))
        {
            if (const auto picture = surface->frosted(); picture.isValid())
            {
                const juce::Graphics::ScopedSaveState state(g);
                juce::Path outline;
                outline.addRoundedRectangle(area, radius);
                g.reduceClipRegion(outline);
                g.setOpacity(1.0f);
                g.drawImage(picture, component.getLocalArea(parent, parent->getLocalBounds()).toFloat());
            }
            break;
        }
    shape(g, area, radius, fill);
}

juce::Rectangle<int> glass::Button::face() const
{
    const auto area = getLocalBounds().withTrimmedBottom(caption);
    const int side = juce::jmin(area.getWidth(), area.getHeight());
    return round ? area.withSizeKeepingCentre(side, side) : area;
}

// A few wide, faint shapes in place of a blur.
void glass::shadow(juce::Graphics& g, juce::Rectangle<float> area, float radius)
{
    g.setColour(juce::Colours::black.withAlpha(0.055f));
    for (int ring = 6; ring >= 1; --ring) g.fillRoundedRectangle(area.translated(0.0f, 5.0f).expanded((float) ring * 2.0f), radius + (float) ring * 2.0f);
}

void glass::Button::buttonStateChanged()
{
    TextButton::buttonStateChanged();
    if ((isDown() ? 1.0f : 0.0f) == amount || isTimerRunning()) return;
    steppedAt = juce::Time::getMillisecondCounter();
    startTimerHz(60);
}

void glass::Button::timerCallback()
{
    const auto time = juce::Time::getMillisecondCounter();
    const float seconds = (float) (time - steppedAt) / 1000.0f;
    steppedAt = time;
    amount = isDown() ? juce::jmin(1.0f, amount + seconds / pressSeconds) : juce::jmax(0.0f, amount - seconds / releaseSeconds);
    if (amount == (isDown() ? 1.0f : 0.0f)) stopTimer();
    if (amount == 0.0f) behind = {};
    repaint();
}

void glass::Button::paintLens(juce::Graphics& g, juce::Colour tint)
{
    const auto area = face();
    if (slowFrames >= 3) { shape(g, area.toFloat().reduced(swell), 1000.0f, tint.brighter(0.25f)); return; }
    const double started = juce::Time::getMillisecondCounterHiRes();
    const float scale = juce::jlimit(1.0f, 3.0f, (float) g.getInternalContext().getPhysicalPixelScaleFactor());
    const int width = juce::roundToInt((float) (area.getWidth() + 2 * pad) * scale), height = juce::roundToInt((float) (area.getHeight() + 2 * pad) * scale);
    if (behind.isNull() || behindScale != scale || behind.getWidth() != width || behind.getHeight() != height)
    {
        behindScale = scale;
        behind = juce::Image(juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
        for (auto* parent = getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
            if (auto* surface = dynamic_cast<Surface*>(parent))
            {
                juce::Graphics picture(behind);
                const auto origin = parent->getLocalPoint(this, area.getPosition());
                picture.addTransform(juce::AffineTransform::translation((float) (pad - origin.x), (float) (pad - origin.y)).scaled(scale));
                surface->paintBehind(picture);
                break;
            }
    }
    g.drawImage(refract(behind, scale, tint, smooth(0.0f, 1.0f, amount)), area.toFloat());
    slowFrames = juce::Time::getMillisecondCounterHiRes() - started > slowestMilliseconds ? slowFrames + 1 : 0;
}
