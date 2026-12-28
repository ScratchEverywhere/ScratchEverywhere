#pragma once
#include "dither.hpp"
#include <cstdint>
#include <playdate.hpp>
#include <renderer.hpp>

namespace PlaydateGfx {

constexpr LCDColor black = static_cast<LCDColor>(kColorBlack);
constexpr LCDColor white = static_cast<LCDColor>(kColorWhite);

inline int luminance(int r, int g, int b) {
    return (r * 77 + g * 151 + b * 28) >> 8;
}

uint8_t bayerThreshold(int x, int y);

LCDColor color(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);

bool prefersWhite(uint8_t r, uint8_t g, uint8_t b);

void fillRoundedRect(int x, int y, int w, int h, const CornerRadii &radii, LCDColor color);

} // namespace PlaydateGfx
