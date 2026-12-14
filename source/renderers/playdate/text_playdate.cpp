#include "text_playdate.hpp"
#include "gfx_playdate.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <log.hpp>
#include <unordered_map>

namespace {
constexpr const char *defaultFont = "/System/Fonts/Roobert-10-Bold.pft";

constexpr float baseScale = 0.5f;

std::unordered_map<std::string, LCDFont *> fonts;

LCDFont *loadFont(const std::string &path) {
    const auto found = fonts.find(path);
    if (found != fonts.end()) return found->second;

    const char *err = nullptr;
    LCDFont *font = se_pd->graphics->loadFont(path.c_str(), &err);
    if (!font) Log::logError("Could not load the font " + path + (err ? std::string(": ") + err : ""));
    fonts[path] = font;
    return font;
}

std::vector<std::string> splitLines(const std::string &text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        const size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            lines.push_back(text.substr(start));
            return lines;
        }
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
}
} // namespace

TextObjectPlaydate::TextObjectPlaydate(std::string txt, double posX, double posY, std::string fontPath)
    : TextObject(txt, posX, posY, fontPath) {
    font = loadFont(!fontPath.empty() && fontPath[0] == '/' ? fontPath : defaultFont);
    if (!font) font = loadFont(defaultFont);
}

TextObjectPlaydate::~TextObjectPlaydate() {
    freeCache();
}

void TextObjectPlaydate::cleanupText() {
    fonts.clear();
}

void TextObjectPlaydate::freeCache() {
    if (cache) se_pd->graphics->freeBitmap(cache);
    cache = nullptr;
}

void TextObjectPlaydate::setText(std::string txt) {
    text = txt;
}

int TextObjectPlaydate::factor() const {
    return std::clamp(static_cast<int>(std::lround(scale / baseScale)), 1, 4);
}

int TextObjectPlaydate::lineHeight() const {
    return font ? se_pd->graphics->getFontHeight(font) : 12;
}

int TextObjectPlaydate::textWidth(const std::string &txt) const {
    if (!font) return static_cast<int>(txt.size()) * 6;
    return se_pd->graphics->getTextWidth(font, txt.c_str(), std::strlen(txt.c_str()), kUTF8Encoding, 0);
}

void TextObjectPlaydate::measure(const std::string &txt, int &width, int &height) const {
    width = 0;
    const auto lines = splitLines(txt);
    for (const auto line : lines)
        width = std::max(width, textWidth(line));
    height = lineHeight() * static_cast<int>(lines.size());
}

void TextObjectPlaydate::drawLines(int x, int y, bool white) const {
    if (!font) return;
    const auto *gfx = se_pd->graphics;
    gfx->setFont(font);
    const LCDBitmapDrawMode previous = gfx->setDrawMode(white ? kDrawModeFillWhite : kDrawModeFillBlack);
    const int step = lineHeight();
    for (const auto line : splitLines(text)) {
        if (!line.empty()) gfx->drawText(line.c_str(), std::strlen(line.c_str()), kUTF8Encoding, x, y);
        y += step;
    }
    gfx->setDrawMode(previous);
}

void TextObjectPlaydate::render(int xPos, int yPos) {
    if (!font || text.empty()) return;
    const uint8_t r = (color >> 24) & 0xFF, g = (color >> 16) & 0xFF, b = (color >> 8) & 0xFF, a = color & 0xFF;
    if (a < 64) return;
    const bool white = PlaydateGfx::prefersWhite(r, g, b);

    int width, height;
    measure(text, width, height);
    const int multiple = factor();
    const bool rotated = std::abs(rotation) > 0.05f;

    if (multiple == 1 && !rotated) {
        int drawX = xPos, drawY = yPos;
        if (centerAligned) {
            drawX -= width / 2;
            drawY -= height / 2;
        }
        drawLines(drawX, drawY, white);
        return;
    }

    if (width <= 0 || height <= 0) return;
    const auto *gfx = se_pd->graphics;
    if (!cache || cachedText != text || cachedColor != color || cachedFactor != multiple) {
        freeCache();
        cache = gfx->newBitmap(width, height, kColorClear);
        if (!cache) return;
        gfx->pushContext(cache);
        drawLines(0, 0, white);
        gfx->popContext();
        cachedText = text;
        cachedColor = color;
        cachedFactor = multiple;
    }

    const float w = static_cast<float>(width * multiple), h = static_cast<float>(height * multiple);
    const float left = centerAligned ? xPos - w / 2 : xPos;
    const float top = centerAligned ? yPos - h / 2 : yPos;
    if (rotated) {
        gfx->drawRotatedBitmap(cache, static_cast<int>(std::lround(left + w / 2)), static_cast<int>(std::lround(top + h / 2)),
                               rotation, 0.5f, 0.5f, static_cast<float>(multiple), static_cast<float>(multiple));
    } else {
        gfx->drawScaledBitmap(cache, static_cast<int>(std::lround(left)), static_cast<int>(std::lround(top)),
                              static_cast<float>(multiple), static_cast<float>(multiple));
    }
}

std::vector<float> TextObjectPlaydate::getSize() {
    int width, height;
    measure(text, width, height);
    const int multiple = factor();
    return {static_cast<float>(width * multiple), static_cast<float>(height * multiple)};
}

std::vector<float> TextObjectPlaydate::getStringSize(const std::string &txt) {
    int width, height;
    measure(txt, width, height);
    const int multiple = factor();
    return {static_cast<float>(width * multiple), static_cast<float>(height * multiple)};
}
