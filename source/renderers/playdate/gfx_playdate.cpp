#include "gfx_playdate.hpp"
#include <algorithm>
#include <cmath>
#ifdef ENABLE_MENU
#include <menuManager.hpp>
#endif

namespace PlaydateGfx {

static DitherSettings projectSettings;
static const DitherSettings defaultSettings;

void setProjectDither(const DitherSettings &settings) {
    projectSettings = settings;
}

const DitherSettings &projectDither() {
    return projectSettings;
}

const DitherSettings &activeDither() {
#ifdef ENABLE_MENU
    if (MenuManager::currentMenu != MenuId::Ingame) return defaultSettings;
#endif
    return projectSettings;
}

DitherSettings parseDither(const std::string &mode, const std::string &level) {
    DitherSettings settings;
    if (mode == "bayer4") settings.mode = DitherMode::Bayer4;
    else if (mode == "diffusion") settings.mode = DitherMode::Diffusion;
    else if (mode == "threshold") settings.mode = DitherMode::Threshold;

    if (level == "darkest") settings.bias = -80;
    else if (level == "darker") settings.bias = -40;
    else if (level == "lighter") settings.bias = 40;
    else if (level == "lightest") settings.bias = 80;
    return settings;
}

std::string ditherCacheSuffix(const DitherSettings &settings) {
    if (settings == DitherSettings()) return "";
    return ".d" + std::to_string(static_cast<int>(settings.mode)) + "b" + std::to_string(settings.bias);
}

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

const uint8_t *ditherTable(DitherMode mode) {
    static uint8_t bayer8[64], bayer4[64], threshold[64];
    static bool built = false;
    if (!built) {
        static constexpr uint8_t small[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 8; x++) {
                bayer8[y * 8 + x] = bayerThreshold(x, y);
                bayer4[y * 8 + x] = static_cast<uint8_t>(small[(y & 3) * 4 + (x & 3)] * 16 + 8);
                threshold[y * 8 + x] = 128;
            }
        }
        built = true;
    }
    switch (mode) {
    case DitherMode::Bayer4:
        return bayer4;
    case DitherMode::Threshold:
        return threshold;
    default:
        return bayer8;
    }
}

Ditherer::Ditherer(const DitherSettings &settings, int width)
    : settings_(settings), width_(width), table_(ditherTable(settings.mode)) {
    if (settings.mode == DitherMode::Diffusion) {
        current_.assign(static_cast<size_t>(width) + 2, 0);
        next_.assign(static_cast<size_t>(width) + 2, 0);
    }
}

void Ditherer::startRow(int y) {
    y_ = y;
    if (settings_.mode != DitherMode::Diffusion) return;
    std::swap(current_, next_);
    std::fill(next_.begin(), next_.end(), 0);
}

bool Ditherer::decide(int x, int value) {
    if (settings_.mode != DitherMode::Diffusion) return value + settings_.bias > table_[((y_ & 7) << 3) | (x & 7)];

    const int wanted = value + settings_.bias + current_[x + 1];
    const bool white = wanted > 127;
    const int error = wanted - (white ? 255 : 0);
    current_[x + 2] += error * 7 / 16;
    next_[x] += error * 3 / 16;
    next_[x + 1] += error * 5 / 16;
    next_[x + 2] += error / 16;
    return white;
}

LCDColor color(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    const DitherSettings &settings = activeDither();
    const int lum = std::clamp(luminance(r, g, b) + settings.bias, 0, 255);
    if (a >= 253) {
        if (lum <= 3) return black;
        if (lum >= 252) return white;
    }

    static uint8_t pattern[16];
    static int cachedLum = -1, cachedAlpha = -1;
    static DitherMode cachedMode = DitherMode::Bayer8;
    if (lum != cachedLum || a != cachedAlpha || settings.mode != cachedMode) {
        const uint8_t *table = ditherTable(settings.mode);
        for (int y = 0; y < 8; y++) {
            uint8_t colorRow = 0, maskRow = 0;
            for (int x = 0; x < 8; x++) {
                if (lum > table[y * 8 + x]) colorRow |= 0x80 >> x;
                if (a > bayerThreshold(x, y)) maskRow |= 0x80 >> x;
            }
            pattern[y] = colorRow;
            pattern[8 + y] = maskRow;
        }
        cachedLum = lum;
        cachedAlpha = a;
        cachedMode = settings.mode;
    }
    return reinterpret_cast<LCDColor>(pattern);
}

bool prefersWhite(uint8_t r, uint8_t g, uint8_t b) {
    return luminance(r, g, b) + activeDither().bias >= 128;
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
