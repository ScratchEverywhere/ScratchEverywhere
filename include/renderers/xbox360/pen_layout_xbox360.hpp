#pragma once
#include <algorithm>
#include <cmath>

namespace xbox360_pen {

struct PenDimensions {
    int width = 480;
    int height = 360;
};

struct StageViewport {
    float x = 0.0f;
    float y = 0.0f;
    float width = 480.0f;
    float height = 360.0f;
};

struct PenPixel {
    int x = 0;
    int y = 0;
};

/// Computes pen render-target dimensions, preserving Scratch stage aspect ratio in HQ mode.
inline PenDimensions computePenDimensions(
    int projectWidth,
    int projectHeight,
    int screenWidth,
    int screenHeight,
    bool hqpen,
    int maxTextureSize) {
    const int projW = projectWidth > 0 ? projectWidth : 480;
    const int projH = projectHeight > 0 ? projectHeight : 360;
    int penW = projW;
    int penH = projH;
    if (hqpen && screenWidth > 0 && screenHeight > 0) {
        if (projW / static_cast<double>(screenWidth) < projH / static_cast<double>(screenHeight)) {
            penW = static_cast<int>(std::lround(projW * (screenHeight / static_cast<double>(projH))));
            penH = screenHeight;
        } else {
            penW = screenWidth;
            penH = static_cast<int>(std::lround(projH * (screenWidth / static_cast<double>(projW))));
        }
    }
    const int maxSize = maxTextureSize > 0 ? maxTextureSize : 1;
    return {
        std::clamp(penW, 1, maxSize),
        std::clamp(penH, 1, maxSize),
    };
}

/// Computes the centered, aspect-preserving stage rectangle on the active output surface.
inline StageViewport computeStageViewport(int projectWidth, int projectHeight, int screenWidth, int screenHeight) {
    const float sw = static_cast<float>(screenWidth > 0 ? screenWidth : 480);
    const float sh = static_cast<float>(screenHeight > 0 ? screenHeight : 360);
    const float pw = static_cast<float>(projectWidth > 0 ? projectWidth : 480);
    const float ph = static_cast<float>(projectHeight > 0 ? projectHeight : 360);
    StageViewport vp{0.0f, 0.0f, sw, sh};
    if (sw / sh > pw / ph) {
        vp.width = pw * (sh / ph);
        vp.x = (sw - vp.width) * 0.5f;
    } else {
        vp.height = ph * (sw / pw);
        vp.y = (sh - vp.height) * 0.5f;
    }
    return vp;
}

/// Converts centered Scratch coordinates to pixel coordinates inside the pen surface.
inline PenPixel scratchToPenPixel(double scratchX, double scratchY, float penScaleY, int penWidth, int penHeight) {
    return {
        static_cast<int>(std::floor(scratchX * penScaleY + penWidth * 0.5)),
        static_cast<int>(std::floor(-scratchY * penScaleY + penHeight * 0.5)),
    };
}

} // namespace xbox360_pen
