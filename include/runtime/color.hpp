#pragma once
#include <se_export.hpp>

#include <algorithm>
#include <cmath>

// I don't see any reason for these to be double so i just made them float to save memory
struct SE_EXPORT Color {
    float hue;
    float saturation;
    float brightness;
    float transparency;

    bool operator==(const Color &other) const {
        return hue == other.hue &&
               saturation == other.saturation &&
               brightness == other.brightness &&
               transparency == other.transparency;
    }
};

struct SE_EXPORT ColorRGBA {
    float r;
    float g;
    float b;
    float a;

    bool operator==(const ColorRGBA &other) const {
        return r == other.r &&
               g == other.g &&
               b == other.b &&
               a == other.a;
    }
};

inline ColorRGBA CSBT2RGBA(const Color &color) {
    const float C = (color.saturation / 100) * (color.brightness / 100);
    const double sector = color.hue * 0.06;
    const float X = C * (1 - std::fabs(sector - 2 * std::trunc(sector / 2) - 1));
    const float m = color.brightness / 100 - C;

    if (color.hue >= 0 && color.hue < 50.0 / 3) return {(C + m) * 255, (X + m) * 255, m * 255};
    if (color.hue >= 50.0 / 3 && color.hue < 100.0 / 3) return {(X + m) * 255, (C + m) * 255, m * 255};
    if (color.hue >= 100.0 / 3 && color.hue < 150.0 / 3) return {m * 255, (C + m) * 255, (X + m) * 255};
    if (color.hue >= 150.0 / 3 && color.hue < 200.0 / 3) return {m * 255, (X + m) * 255, (C + m) * 255};
    if (color.hue >= 200.0 / 3 && color.hue < 250.0 / 3) return {(X + m) * 255, m * 255, (C + m) * 255};
    return {(C + m) * 255, m * 255, (X + m) * 255, 255 * (1 - color.transparency / 100)};
}

inline Color RGBA2CSBO(const ColorRGBA &color) {
    const float r = color.r / 255.0f;
    const float g = color.g / 255.0f;
    const float b = color.b / 255.0f;

    float a;
    if (color.a == 0) {
        a = 0.0f;
    } else {
        a = (1.0f - (color.a / 255.0f)) * 100.0f;
    }

    const float cmax = fmax(r, fmax(g, b));
    const float diff = cmax - fmin(r, fmin(g, b));

    const float s = (cmax == 0) ? 0 : (diff / cmax) * 100;

    if (diff == 0) goto end;
    if (cmax == r) return {static_cast<float>(fmod(60 * ((g - b) / diff) + 360, 360)) * 100.0f / 360, s, cmax * 100, a};
    if (cmax == g) return {static_cast<float>(fmod(60 * ((b - r) / diff) + 120, 360)) * 100.0f / 360, s, cmax * 100, a};
    if (cmax == b) return {static_cast<float>(fmod(60 * ((r - g) / diff) + 240, 360)) * 100.0f / 360, s, cmax * 100, a};

end:
    return {0, s, cmax * 100, a};
}

struct SE_EXPORT PenColor {
#if defined(__PSP__) || defined(__PLAYDATE__) || defined(__NDS__)
    using Number = float;
#else
    using Number = double;
#endif

    Number hue = 66.66;
    Number saturation = 100;
    Number brightness = 100;
    Number transparency = 0;

    void changed() { isStale = true; }

    const ColorRGBA &rgb() {
        if (isStale) drawn = toRGB(hue, saturation / 100, brightness / 100);
        isStale = false;
        return drawn;
    }

    void set(const Color &color) {
        const ColorRGBA from = CSBT2RGBA(color);
        hue = setFromRGB(std::round(from.r), std::round(from.g), std::round(from.b)) / 360 * 100;
        transparency = color.transparency;
        changed();
    }

    void setShade(Number shade) {
        const ColorRGBA full = toRGB(hue, 1, 1);
        if (shade > 100) shade = 200 - shade;
        const bool dark = shade < 50;
        const Number amount = dark ? (10 + shade) / 60 : (shade - 50) / 60;
        const auto mix = [&](Number channel) {
            return dark ? amount * channel : (1 - amount) * channel + amount * 255;
        };
        hue = 100 * setFromRGB(mix(full.r), mix(full.g), mix(full.b)) / 360;
        changed();
    }

  private:
    ColorRGBA drawn = {0, 0, 255, 255};
    bool isStale = false;

    Number setFromRGB(Number red, Number green, Number blue) {
        const Number r = red / 255, g = green / 255, b = blue / 255;
        const Number low = std::min(std::min(r, g), b), high = std::max(std::max(r, g), b);
        Number degrees = 0, s = 0;
        if (low != high) {
            const Number difference = r == low ? g - b : g == low ? b - r
                                                                  : r - g;
            const Number sector = r == low ? 3 : g == low ? 5
                                                          : 1;
            degrees = (sector - difference / (high - low)) * 60;
            if (degrees >= 360) degrees -= 360;
            s = (high - low) / high;
        }
        saturation = s * 100;
        brightness = high * 100;
        return degrees;
    }

    static ColorRGBA toRGB(Number hue, Number s, Number v) {
        s = std::min<Number>(s, 1);
        v = std::min<Number>(v, 1);
        Number degrees = hue * 360 / 100;
        if (!(degrees >= 0 && degrees < 720)) degrees = 0;
        if (degrees >= 360) degrees -= 360;
        const Number position = degrees / 60;
        const int sector = static_cast<int>(position);
        const Number f = position - sector;
        const auto channel = [](Number value) { return static_cast<float>(std::floor(value * 255)); };
        const float high = channel(v), low = channel(v * (1 - s));
        const float falling = channel(v * (1 - s * f)), rising = channel(v * (1 - s * (1 - f)));
        switch (sector) {
        case 1:
            return {falling, high, low, 255};
        case 2:
            return {low, high, rising, 255};
        case 3:
            return {low, falling, high, 255};
        case 4:
            return {rising, low, high, 255};
        case 5:
            return {high, low, falling, 255};
        default:
            return {high, rising, low, 255};
        }
    }
};
