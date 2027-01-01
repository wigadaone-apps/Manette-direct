// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01: the app's backdrop (Paint::Kind::Space), a night
// blue, lighter at the top where the logo's blue glows softly.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lunanx::ui
{
// The plain colour, where the picture below is not drawn.
inline constexpr std::uint32_t kNight = 0xff0a1122;

// The whole picture, rows from the top, B G R X. Each shade is worked out
// finely, then rounded with a little noise: 8 bits alone would show its steps.
inline std::vector<std::uint8_t> NightBackdrop(int width, int height)
{
    width = std::max(1, width);
    height = std::max(1, height);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
    constexpr float top[3] = {50, 25, 14}, bottom[3] = {20, 10, 6}, glow[3] = {255, 131, 77};
    std::uint32_t noise = 0x1A5EC;
    std::size_t at = 0;
    for (int y = 0; y < height; ++y)
    {
        const float down = static_cast<float>(y) / height, fade = down * down * (3 - 2 * down);
        for (int x = 0; x < width; ++x)
        {
            // From just above the top, in the middle.
            const float dx = (static_cast<float>(x) / width - .5f) * 1.5f, dy = down + .12f;
            const float near = std::max(0.f, 1 - std::sqrt(dx * dx + dy * dy) / .85f), light = near * near * .13f;
            noise = noise * 1664525u + 1013904223u;
            const float grain = static_cast<float>(noise >> 8) / 16777216.f;
            for (int c = 0; c < 3; ++c)
            {
                const float night = top[c] + (bottom[c] - top[c]) * fade;
                pixels[at++] = static_cast<std::uint8_t>(night + (glow[c] - night) * light + grain);
            }
            pixels[at++] = 255;
        }
    }
    return pixels;
}
} // namespace lunanx::ui
