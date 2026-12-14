#include "gfx_playdate.hpp"
#include <algorithm>
#include <cmath>

namespace PlaydateGfx {

static constexpr uint8_t bayer[64] = {
    0, 32, 8, 40, 2, 34, 10, 42,
    48, 16, 56, 24, 50, 18, 58, 26,
    12, 44, 4, 36, 14, 46, 6, 38,
    60, 28, 52, 20, 62, 30, 54, 22,
    3, 35, 11, 43, 1, 33, 9, 41,
    51, 19, 59, 27, 49, 17, 57, 25,
    15, 47, 7, 39, 13, 45, 5, 37,
    63, 31, 55, 23, 61, 29, 53, 21};

uint8_t bayerThreshold(int x, int y) {
    return static_cast<uint8_t>(bayer[((y & 7) << 3) | (x & 7)] * 4 + 2);
}

LCDColor color(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    const int lum = luminance(r, g, b);
    if (a >= 253) {
        if (lum <= 3) return black;
        if (lum >= 252) return white;
    }

    static uint8_t pattern[16];
    static int cachedLum = -1, cachedAlpha = -1;
    if (lum != cachedLum || a != cachedAlpha) {
        for (int y = 0; y < 8; y++) {
            uint8_t colorRow = 0, maskRow = 0;
            for (int x = 0; x < 8; x++) {
                const int threshold = bayerThreshold(x, y);
                if (lum > threshold) colorRow |= 0x80 >> x;
                if (a > threshold) maskRow |= 0x80 >> x;
            }
            pattern[y] = colorRow;
            pattern[8 + y] = maskRow;
        }
        cachedLum = lum;
        cachedAlpha = a;
    }
    return reinterpret_cast<LCDColor>(pattern);
}

bool prefersWhite(uint8_t r, uint8_t g, uint8_t b) {
    return luminance(r, g, b) >= 128;
}

static int cornerInset(int radius, int row) {
    const float dy = radius - row - 0.5f;
    const float dx = std::sqrt(std::max(0.0f, static_cast<float>(radius * radius) - dy * dy));
    return radius - static_cast<int>(dx + 0.5f);
}

void fillRoundedRect(int x, int y, int w, int h, const CornerRadii &radii, LCDColor color) {
    if (w <= 0 || h <= 0) return;
    const auto *gfx = se_pd->graphics;

    const int maxRadius = std::min(w, h) / 2;
    const int tl = std::clamp(radii.topLeft, 0, maxRadius);
    const int tr = std::clamp(radii.topRight, 0, maxRadius);
    const int br = std::clamp(radii.bottomRight, 0, maxRadius);
    const int bl = std::clamp(radii.bottomLeft, 0, maxRadius);

    const int top = std::max(tl, tr);
    const int bottom = std::max(bl, br);
    for (int row = 0; row < top; row++) {
        const int left = row < tl ? cornerInset(tl, row) : 0;
        const int right = row < tr ? cornerInset(tr, row) : 0;
        gfx->fillRect(x + left, y + row, w - left - right, 1, color);
    }
    if (h - top - bottom > 0) gfx->fillRect(x, y + top, w, h - top - bottom, color);
    for (int row = 0; row < bottom; row++) {
        const int left = row < bl ? cornerInset(bl, row) : 0;
        const int right = row < br ? cornerInset(br, row) : 0;
        gfx->fillRect(x + left, y + h - 1 - row, w - left - right, 1, color);
    }
}

} // namespace PlaydateGfx
