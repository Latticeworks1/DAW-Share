#include "Backdrop.h"

namespace
{
constexpr int finest = 320; // columns that are computed, whatever the size of the window
float limit(float v) { return juce::jlimit(0.0f, 1.0f, v); }
}

void Backdrop::setSize(int w, int h)
{
    if (w <= 0 || h <= 0 || (w == width && h == height)) return;
    width = w;
    height = h;
    const int columns = juce::jmin(finest, width), rows = juce::jmax(2, columns * height / width);
    constexpr float space[] {0.050f, 0.052f, 0.060f}, lamp[] {0.200f, 0.212f, 0.245f};
    const auto spot = [](float u, float v, float x, float y, float wide, float high)
    {
        const float dx = (u - x) / wide, dy = (v - y) / high;
        return std::exp(-(dx * dx + dy * dy));
    };
    std::vector<float> field((size_t) (columns * rows * 3));
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < columns; ++x)
        {
            const float u = (float) x / (float) (columns - 1), v = (float) y / (float) (rows - 1);
            const float amount = 0.75f * spot(u, v, 0.18f, -0.05f, 0.75f, 0.65f) + 0.95f * spot(u, v, 0.62f, 1.12f, 0.60f, 0.50f);
            for (int c = 0; c < 3; ++c) field[(size_t) ((y * columns + x) * 3 + c)] = limit(space[c] + lamp[c] * amount);
        }
    develop(field, columns, rows);
}

void Backdrop::develop(const std::vector<float>& field, int columns, int rows)
{
    // Enlarged between the computed points, with less than one step of noise so that slow gradients show no bands.
    juce::Image large(juce::Image::RGB, width, height, false, juce::SoftwareImageType());
    {
        juce::Image::BitmapData pixels(large, juce::Image::BitmapData::writeOnly);
        juce::uint32 seed = 0x9e3779b9u;
        const float acrossStep = (float) (columns - 1) / (float) juce::jmax(1, width - 1), downStep = (float) (rows - 1) / (float) juce::jmax(1, height - 1);
        std::vector<float> line((size_t) (columns * 3 + 3));
        for (int y = 0; y < height; ++y)
        {
            const float down = (float) y * downStep;
            const int row = juce::jmin(rows - 2, (int) down);
            const float b = down - (float) row;
            const float* upper = field.data() + row * columns * 3;
            const float* lower = upper + columns * 3;
            for (int i = 0; i < columns * 3; ++i) line[(size_t) i] = (upper[i] * (1.0f - b) + lower[i] * b) * 255.0f;
            auto* target = pixels.getLinePointer(y);
            for (int x = 0; x < width; ++x, target += pixels.pixelStride)
            {
                const float across = (float) x * acrossStep;
                const int column = juce::jmin(columns - 2, (int) across);
                const float a = across - (float) column;
                const float* near = line.data() + column * 3;
                seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
                const float grain = (float) (seed >> 24) / 255.0f;
                const auto value = [&](int c) { return (juce::uint8) juce::jmin(255, (int) (near[c] * (1.0f - a) + near[c + 3] * a + grain)); };
                reinterpret_cast<juce::PixelRGB*>(target)->setARGB(255, value(0), value(1), value(2));
            }
        }
    }
    sharp = large;

    // Averaged in blocks, then twice over neighbouring blocks, and lifted a little: glass gathers light.
    constexpr int block = 4;
    const int w = juce::jmax(1, columns / block), h = juce::jmax(1, rows / block);
    std::vector<float> small((size_t) (w * h * 3));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
            {
                float sum = 0.0f;
                for (int j = 0; j < block; ++j)
                    for (int i = 0; i < block; ++i) sum += field[(size_t) ((juce::jmin(rows - 1, y * block + j) * columns + juce::jmin(columns - 1, x * block + i)) * 3 + c)];
                small[(size_t) ((y * w + x) * 3 + c)] = sum / (float) (block * block);
            }
    for (int pass = 0; pass < 2; ++pass)
        for (const bool sideways : {true, false})
        {
            const auto before = small;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    for (int c = 0; c < 3; ++c)
                    {
                        float sum = 0.0f;
                        for (int i = -2; i <= 2; ++i)
                            sum += before[(size_t) ((juce::jlimit(0, h - 1, sideways ? y : y + i) * w + juce::jlimit(0, w - 1, sideways ? x + i : x)) * 3 + c)];
                        small[(size_t) ((y * w + x) * 3 + c)] = sum / 5.0f;
                    }
        }
    juce::Image blurred(juce::Image::RGB, w, h, false, juce::SoftwareImageType());
    {
        juce::Image::BitmapData pixels(blurred, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const float* c = small.data() + (y * w + x) * 3;
                const float grey = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                const auto value = [&](int i) { return (juce::uint8) juce::roundToInt(limit(grey + (c[i] - grey) * 1.25f + 0.015f) * 255.0f); };
                reinterpret_cast<juce::PixelRGB*>(pixels.getPixelPointer(x, y))->setARGB(255, value(0), value(1), value(2));
            }
    }
    soft = blurred;
}
