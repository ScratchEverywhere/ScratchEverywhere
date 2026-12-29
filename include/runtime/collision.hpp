#pragma once
#include <se_export.hpp>

#include "renderer.hpp"
#include "types.hpp"
#include <image.hpp>
#include <memory>
#include <vector>

#if defined(__NDS__) || defined(__PSP__) || defined(GAMECUBE)
constexpr unsigned int bitmaskScaleFactor = 3;
#elif defined(__3DS__) || defined(WII) || defined(__XBOX__)
constexpr unsigned int bitmaskScaleFactor = 2;
#else
constexpr unsigned int bitmaskScaleFactor = 1;
#endif

struct SE_EXPORT CollisionMask {
    float maxRadius = 0;
    unsigned int width = 0;
    unsigned int height = 0;
    float scaleFactor = 0;
    float sourceScale = -1.0f;
    float silhouetteScale = 0;
    double largestSize = 0;

    std::vector<bool> alphaPixels;
    std::shared_ptr<Image> image;
    const Image *cachedImagePtr = nullptr;
    unsigned int imgScaleFactor = 1;

    mutable uint64_t checkedGeneration = 0;
    mutable const Image *checkedImage = nullptr;

    mutable std::vector<std::pair<float, float>> outline;
    mutable float outlineStep = 0;

    bool getPixel(int x, int y) const {
        if (x < 0 || x >= (int)width || y < 0 || y >= (int)height) return false;
        if (!alphaPixels.empty()) return alphaPixels[y * width + x];
        return image && image->getAlphaAt(x * imgScaleFactor, y * imgScaleFactor) > 0;
    }

    bool getColor(int x, int y, uint8_t &r, uint8_t &g, uint8_t &b) const {
        if (Render::currentRenderer == Renderers::Citro2D || Render::currentRenderer == Renderers::GL2D)
            return false;
        else {
            if (x < 0 || x >= (int)width || y < 0 || y >= (int)height || !image) return false;
            const int ix = alphaPixels.empty() ? x * imgScaleFactor : x * image->getPixelWidth() / (int)width;
            const int iy = alphaPixels.empty() ? y * imgScaleFactor : y * image->getPixelHeight() / (int)height;
            if (!image->ensureColorData()) return false;
            if (image->getAlphaAt(ix, iy) == 0) return false;
            image->getColorAt(ix, iy, r, g, b);
            return true;
        }
    }
};

namespace collision {
SE_EXPORT std::shared_ptr<CollisionMask> generateCollisionMask(Sprite *sprite, unsigned int scaleFactor = bitmaskScaleFactor, float atLeast = 0.0f);
SE_EXPORT std::shared_ptr<CollisionMask> currentMask(Sprite *sprite);
SE_EXPORT bool pointInSprite(Sprite *sprite, float x, float y);
SE_EXPORT bool spriteInSprite(Sprite *a, Sprite *b);
SE_EXPORT bool spriteOnEdge(Sprite *sprite);

struct SE_EXPORT AABB {
    float left, right, top, bottom;
};

struct ExactBounds {
    double left, right, top, bottom;
};

SE_EXPORT AABB getSpriteBounds(Sprite *sprite);
SE_EXPORT AABB getFenceBounds(Sprite *sprite);
ExactBounds getFenceBounds(Sprite *sprite, double originX, double originY);
SE_EXPORT AABB getDrawnBounds(Sprite *sprite);

SE_EXPORT bool pointInSpriteFast(Sprite *sprite, float x, float y);
SE_EXPORT bool spriteInSpriteFast(Sprite *a, Sprite *b);
SE_EXPORT bool spriteOnEdgeFast(Sprite *sprite);

SE_EXPORT bool isTouchingColor(Sprite *sprite, uint8_t r, uint8_t g, uint8_t b);
SE_EXPORT bool colorIsTouchingColor(Sprite *sprite, uint8_t maskR, uint8_t maskG, uint8_t maskB,
                                    uint8_t targetR, uint8_t targetG, uint8_t targetB);
} // namespace collision
