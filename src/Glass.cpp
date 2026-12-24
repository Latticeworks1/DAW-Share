#include "Glass.h"

namespace
{
constexpr int pad = 14;                       // how far outside itself a lens can see
constexpr float pressSeconds = 0.10f, releaseSeconds = 0.24f;
constexpr double slowestMilliseconds = 8.0;   // half of a frame at 60 per second
int slowFrames = 0;                           // message thread only; after three, controls stay flat until the next launch

float limit(float v) { return juce::jlimit(0.0f, 1.0f, v); }
float smooth(float from, float to, float v) { v = limit((v - from) / (to - from)); return v * v * (3.0f - 2.0f * v); }

// The edge of the glass is a quarter-round bevel. For a ray that enters it, the lean of the surface decides three things:
// how far the ray is bent (Snell), how much light is reflected instead of let through (Fresnel, after Schlick), and, since
// blue is bent more than red, how far apart the colours land. Everything is a function of the depth inside the outline.
constexpr float bevel = 12.0f, index[] {1.47f, 1.50f, 1.53f};

struct Bevel
{
    static constexpr int steps = 128;
    std::array<std::array<float, 3>, steps + 1> bend {}, mirror {}, focus {};
    Bevel()
    {
        for (int i = 0; i <= steps; ++i)
            for (size_t c = 0; c < 3; ++c)
            {
                const float depth = (float) i / (float) steps, spread = (float) c - 1.0f;
                const float lean = juce::jmin(0.9995f, 1.0f - depth);
                bend[(size_t) i][c] = std::tan(std::asin(lean) - std::asin(lean / index[c]));
                const float shifted = limit(1.0f - depth + spread * 0.004f), upright = std::sqrt(1.0f - shifted * shifted);
                mirror[(size_t) i][c] = (0.04f + 0.96f * std::pow(1.0f - upright, 5.0f)) * smooth(1.0f, 0.0f, depth);
                const float away = (depth - 0.26f - spread * 0.09f) / 0.17f;
                focus[(size_t) i][c] = std::exp(-away * away);
            }
    }
};

const Bevel& edge() { static const Bevel table; return table; }

// What the rim adds in one colour. The room has a large lamp at the upper left and a weaker one at the lower right; light
// that enters on one side is also gathered just inside the opposite edge. The lamps are near, so a long edge is lit most at the end
// closest to one: `along` is -1 at the left of the shape and 1 at its right.
float glow(int step, int c, float nx, float ny, float along, float amount)
{
    const float facing = -(nx * 0.5f + ny * 0.866f), part = ((float) c - 1.0f) * 0.11f * (nx * 0.6f + along * 0.6f);
    const float lamp = smooth(0.05f, 0.85f, facing - 0.38f * (1.0f + along) + part), other = smooth(0.10f, 0.90f, -facing - 0.38f * (1.0f - along) + part);
    const auto& table = edge();
    return limit(table.mirror[(size_t) step][(size_t) c] * (0.26f + 1.5f * lamp + 1.0f * other) * (1.0f + 0.5f * amount)
                 + table.focus[(size_t) step][(size_t) c] * (0.035f * lamp + 0.085f * other) * (1.0f + amount));
}

struct Rim { int width, height; float radius, scale; juce::uint32 fill; juce::Image behind; juce::Rectangle<float> window; juce::Image image; };

// The bevel of a resting shape. `window` is where the picture behind it lies, in the shape's own coordinates.
juce::Image develop(const Rim& rim)
{
    const auto& behind = rim.behind;
    const int width = juce::roundToInt((float) rim.width * rim.scale), height = juce::roundToInt((float) rim.height * rim.scale);
    juce::Image result(juce::Image::ARGB, juce::jmax(1, width), juce::jmax(1, height), true, juce::SoftwareImageType());
    juce::Image::BitmapData to(result, juce::Image::BitmapData::writeOnly);
    std::unique_ptr<juce::Image::BitmapData> from;
    if (behind.isValid()) from = std::make_unique<juce::Image::BitmapData>(behind, juce::Image::BitmapData::readOnly);
    const juce::Colour tint(rim.fill);
    const float ink[] {tint.getFloatRed(), tint.getFloatGreen(), tint.getFloatBlue()}, body = tint.getFloatAlpha();
    const float halfWidth = (float) width * 0.5f, halfHeight = (float) height * 0.5f, radius = rim.radius * rim.scale;
    const float band = juce::jmin(bevel * rim.scale, radius * 0.8f), reach = juce::jmin(44.0f, (float) juce::jmin(rim.width, rim.height) * 0.7f);
    const float across = from ? (float) from->width / rim.window.getWidth() : 0.0f, down = from ? (float) from->height / rim.window.getHeight() : 0.0f;
    const auto& table = edge();
    const auto sample = [&](float x, float y, int c)
    {
        x = juce::jlimit(0.0f, (float) from->width - 1.001f, (x - rim.window.getX()) * across - 0.5f);
        y = juce::jlimit(0.0f, (float) from->height - 1.001f, (y - rim.window.getY()) * down - 0.5f);
        const int column = (int) x, row = (int) y;
        const float u = x - (float) column, v = y - (float) row;
        const auto at = [&](int dx, int dy)
        {
            const auto* pixel = reinterpret_cast<const juce::PixelRGB*>(from->getPixelPointer(juce::jmin(column + dx, from->width - 1), juce::jmin(row + dy, from->height - 1)));
            return (float) (c == 0 ? pixel->getRed() : c == 1 ? pixel->getGreen() : pixel->getBlue());
        };
        return ((at(0, 0) * (1 - u) + at(1, 0) * u) * (1 - v) + (at(0, 1) * (1 - u) + at(1, 1) * u) * v) / 255.0f;
    };
    for (int row = 0; row < height; ++row)
    {
        const float y = (float) row + 0.5f - halfHeight, qy = juce::jmax(0.0f, std::abs(y) - (halfHeight - radius));
        const float clear = halfHeight - std::abs(y) <= band ? -1.0f : qy > 0.0f ? halfWidth - radius : halfWidth - band - 1.0f;
        for (int column = 0; column < width; ++column)
        {
            const float x = (float) column + 0.5f - halfWidth;
            if (x < 0.0f && -x < clear) { column = juce::jmax(column, (int) (halfWidth + clear) - 1); continue; } // the flat middle
            const float qx = juce::jmax(0.0f, std::abs(x) - (halfWidth - radius));
            const float length = std::sqrt(qx * qx + qy * qy) + 1.0e-5f, depth = radius - length, cover = limit(depth + 0.5f);
            if (cover <= 0.0f || depth >= band) continue;
            const float nx = std::copysign(qx / length, x), ny = std::copysign(qy / length, y);
            const float into = limit(depth / band);
            const int step = juce::roundToInt(into * (float) Bevel::steps);
            const float solid = from ? smooth(1.0f, 0.2f, into) : 0.0f;
            float add[3], most = 0.0f;
            for (int c = 0; c < 3; ++c) most = juce::jmax(most, add[c] = glow(step, c, nx, ny, x / halfWidth, 0.0f));
            juce::uint8 channels[3];
            for (int c = 0; c < 3; ++c)
            {
                float value = 0.0f;
                if (from)
                {
                    const float bend = table.bend[(size_t) step][(size_t) c] * reach;
                    value = sample(((float) column + 0.5f) / rim.scale - nx * bend, ((float) row + 0.5f) / rim.scale - ny * bend, c);
                    value += (ink[c] - value) * body;
                }
                channels[c] = (juce::uint8) juce::roundToInt(limit(value * solid * (1.0f - add[c]) + add[c]) * cover * 255.0f);
            }
            const auto alpha = juce::jmax(channels[0], channels[1], channels[2], (juce::uint8) juce::roundToInt((1.0f - (1.0f - solid) * (1.0f - most)) * cover * 255.0f));
            reinterpret_cast<juce::PixelARGB*>(to.getPixelPointer(column, row))->setARGB(alpha, channels[0], channels[1], channels[2]);
        }
    }
    return result;
}

// Kept from one paint to the next, the most recently used last. Message thread only.
void drawRim(juce::Graphics& g, juce::Rectangle<float> area, float radius, juce::Colour fill, const juce::Image& behind, juce::Rectangle<float> window)
{
    if (area.getWidth() < 4.0f || area.getHeight() < 4.0f) return;
    static std::vector<Rim> kept;
    constexpr size_t most = 48;
    const float scale = juce::jlimit(1.0f, 3.0f, (float) g.getInternalContext().getPhysicalPixelScaleFactor());
    Rim wanted {juce::roundToInt(area.getWidth()), juce::roundToInt(area.getHeight()), radius, scale, behind.isValid() ? fill.getARGB() : 0u,
                behind, window - area.getPosition(), {}};
    auto found = std::find_if(kept.begin(), kept.end(), [&](const Rim& r)
    {
        return r.width == wanted.width && r.height == wanted.height && r.radius == radius && r.scale == scale && r.fill == wanted.fill
            && r.behind == wanted.behind && r.window == wanted.window;
    });
    if (found == kept.end())
    {
        wanted.image = develop(wanted);
        if (kept.size() >= most) kept.erase(kept.begin());
        kept.push_back(wanted);
        found = kept.end() - 1;
    }
    else { std::rotate(found, found + 1, kept.end()); found = kept.end() - 1; }
    const juce::Graphics::ScopedSaveState state(g);
    const auto middle = area.reduced(juce::jmax(radius, bevel)).getSmallestIntegerContainer().reduced(1);
    if (! middle.isEmpty()) g.excludeClipRegion(middle);
    g.setOpacity(1.0f);
    g.drawImage(found->image, area);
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
            const int step = juce::roundToInt(limit(-distance / juce::jmin(bevel * scale, radius * 0.8f)) * (float) Bevel::steps);
            juce::uint8 channels[3];
            for (int c = 0; c < 3; ++c)
            {
                const float spread = (float) (c - 1);
                float value = sample((float) column + nx * bend * (1.0f + 0.05f * spread), (float) row + ny * bend * (1.0f + 0.05f * spread), c);
                value += (ink[c] - value) * body;
                value += (1.0f - value) * 0.07f * amount;
                value += (1.0f - value) * glow(step, c, nx, ny, x / halfWidth, amount);
                channels[c] = (juce::uint8) juce::roundToInt(limit(value) * cover * 255.0f);
            }
            reinterpret_cast<juce::PixelARGB*>(to.getPixelPointer(column, row))
                ->setARGB((juce::uint8) juce::roundToInt(cover * 255.0f), channels[0], channels[1], channels[2]);
        }
    return result;
}
}

void glass::shape(juce::Graphics& g, juce::Rectangle<float> area, float radius, juce::Colour fill, const juce::Image& behind, juce::Rectangle<float> window)
{
    radius = juce::jmin(radius, area.getHeight() * 0.5f, area.getWidth() * 0.5f);
    g.setColour(fill);
    g.fillRoundedRectangle(area, radius);
    drawRim(g, area, radius, fill, behind, window);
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
                const auto window = component.getLocalArea(parent, parent->getLocalBounds()).toFloat();
                g.drawImage(picture, window);
                shape(g, area, radius, fill, picture, window);
                return;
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
