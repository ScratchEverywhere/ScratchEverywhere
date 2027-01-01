#include "collision.hpp"
#include "color_effects.hpp"
#include "image.hpp"
#include "math.hpp"
#include "renderer.hpp"
#include "runtime.hpp"
#include "types.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <log.hpp>
#include <optional>

#ifdef __XBOX__
static inline float getEffectiveSpriteSize(const Sprite *sprite, const Costume &costume) {
    const bool isHalved = Scratch::bitmapHalfQuality && !costume.isSVG && costume.bitmapResolution == 2;
    if (!costume.isSVG && costume.bitmapResolution == 2 && !isHalved) {
        return sprite->size * 0.5f;
    }
    return sprite->size;
}
#endif

#ifdef __PLAYDATE__
static constexpr bool exactShapes = false;
#else
static constexpr bool exactShapes = bitmaskScaleFactor == 1;
#endif

static inline double drawnSize(const Sprite *sprite) {
    if (sprite->isStage) return 100.0;
    return std::abs(sprite->size) * std::max(std::abs(sprite->stretchX), std::abs(sprite->stretchY)) * 0.01;
}

static std::shared_ptr<CollisionMask> generateSilhouette(const Sprite *sprite, const Costume &costume, const std::shared_ptr<Image> &image, float atLeast) {
    const double largestSide = std::ceil(std::max(image->getExactWidth(), image->getExactHeight()));
    double limit = 1.0;
    while (largestSide * limit * 2.0 <= 2048.0 && limit < 256.0)
        limit *= 2.0;

    double scale = 1.0 / 256.0;
    while (scale < limit && (scale < atLeast || scale * 100.0 < drawnSize(sprite)))
        scale *= 2.0;

    auto mask = std::make_shared<CollisionMask>();
    if (!image->silhouetteAlpha(static_cast<float>(scale), mask->alphaPixels, mask->width, mask->height)) return nullptr;
    mask->silhouetteScale = static_cast<float>(scale);
    mask->largestSize = scale < limit ? scale * 100.0 : std::numeric_limits<double>::infinity();
    mask->scaleFactor = static_cast<float>(1.0 / scale);
    mask->sourceScale = image->getScale();
    mask->cachedImagePtr = image.get();
    if (Render::currentRenderer != Renderers::Citro2D && Render::currentRenderer != Renderers::GL2D) mask->image = image;

    const float centerX = costume.rotationCenterX * scale;
    const float centerY = costume.rotationCenterY * scale;
    float maxDistSq = -1;
    for (int y = 0; y < (int)mask->height; y++) {
        for (int x = 0; x < (int)mask->width; x++) {
            if (!mask->alphaPixels[y * mask->width + x]) continue;
            const float dx = x - centerX;
            const float dy = y - centerY;
            maxDistSq = std::max(maxDistSq, dx * dx + dy * dy);
        }
    }
    if (maxDistSq >= 0) mask->maxRadius = (std::sqrt(maxDistSq) + 3.0f) * mask->scaleFactor;
    return mask;
}

std::shared_ptr<CollisionMask> collision::generateCollisionMask(Sprite *sprite, unsigned int scaleFactor, float atLeast) {
    const auto &costume = sprite->costumes[sprite->currentCostume];
    auto imgFind = Scratch::costumeImages.find(costume.fullName);
    if (imgFind == Scratch::costumeImages.end()) {
        Log::logWarning("[Collision] Failed to find image for sprite: " + sprite->name);
        return nullptr;
    }

    if (exactShapes && scaleFactor == 1 && costume.isSVG) {
        auto silhouette = generateSilhouette(sprite, costume, imgFind->second, atLeast);
        if (silhouette) return silhouette;
    }

#if !defined(__NDS__) && !defined(__PSP__) && !defined(GAMECUBE) && !defined(__XBOX__) && !defined(__PLAYDATE__)
    {
        auto mask = std::make_shared<CollisionMask>();
        float rasterScale = 1.0f;
        if (imgFind->second->rasterizeSVGAlpha(scaleFactor, mask->alphaPixels, mask->width, mask->height, rasterScale)) {
            mask->scaleFactor = (float)scaleFactor / rasterScale;
            mask->sourceScale = imgFind->second->getScale();
            mask->cachedImagePtr = imgFind->second.get();
            if (Render::currentRenderer != Renderers::Citro2D && Render::currentRenderer != Renderers::GL2D) mask->image = imgFind->second;

            const float centerX = costume.rotationCenterX / mask->scaleFactor;
            const float centerY = costume.rotationCenterY / mask->scaleFactor;
            float maxDistSq = 0;
            for (int y = 0; y < (int)mask->height; y++) {
                for (int x = 0; x < (int)mask->width; x++) {
                    if (!mask->alphaPixels[y * mask->width + x]) continue;
                    const float dx = x - centerX;
                    const float dy = y - centerY;
                    maxDistSq = std::max(maxDistSq, dx * dx + dy * dy);
                }
            }
            mask->maxRadius = std::sqrt(maxDistSq) * mask->scaleFactor;
            return mask;
        }
    }
#endif

#ifdef __XBOX__
    constexpr bool alphaOnly = true;
#else
    bool alphaOnly;
    {
        ImageData probe = imgFind->second->getPixels();
        alphaOnly = probe.pixels == nullptr && imgFind->second->hasAlphaData();
        if (probe.pixels && (Render::currentRenderer == Renderers::Citro2D || Render::currentRenderer == Renderers::GL2D)) free(probe.pixels);
    }
#endif
    if (alphaOnly) {
        const std::shared_ptr<Image> &image = imgFind->second;
        if (!image->hasAlphaData()) return nullptr;

        const int srcW = image->getPixelWidth();
        const int srcH = image->getPixelHeight();
        const float srcScale = image->getScale();

        auto mask = std::make_shared<CollisionMask>();
        // Keep the final partial cell: small/odd-sized costumes must not lose
        // their last source row or column when the collision grid is reduced.
        mask->width = (srcW + scaleFactor - 1) / scaleFactor;
        mask->height = (srcH + scaleFactor - 1) / scaleFactor;
        mask->scaleFactor = (float)scaleFactor / srcScale;
        mask->sourceScale = srcScale;
        mask->image = image;
        mask->cachedImagePtr = image.get();
        mask->imgScaleFactor = scaleFactor;

        const float centerX = costume.rotationCenterX / mask->scaleFactor;
        const float centerY = costume.rotationCenterY / mask->scaleFactor;
        float maxDistSq = 0;

        for (int y = 0; y < (int)mask->height; y++) {
            for (int x = 0; x < (int)mask->width; x++) {
                if (image->getAlphaAt(x * scaleFactor, y * scaleFactor) == 0) continue;
                const float dx = x - centerX;
                const float dy = y - centerY;
                const float distSq = dx * dx + dy * dy;
                if (distSq > maxDistSq) maxDistSq = distSq;
            }
        }

        mask->maxRadius = std::sqrt(maxDistSq) * mask->scaleFactor;
        return mask;
    }

    ImageData imgData = imgFind->second->getPixels();
    if (!imgData.pixels) return nullptr;

    auto mask = std::make_shared<CollisionMask>();
    mask->width = (imgData.width + scaleFactor - 1) / scaleFactor;
    mask->height = (imgData.height + scaleFactor - 1) / scaleFactor;
    mask->scaleFactor = (float)scaleFactor / imgData.scale;
    mask->sourceScale = imgData.scale;
    mask->cachedImagePtr = imgFind->second.get();

    const float centerX = costume.rotationCenterX / mask->scaleFactor;
    const float centerY = costume.rotationCenterY / mask->scaleFactor;
    float maxDistSq = 0;

    uint32_t *pixels = (uint32_t *)imgData.pixels;

    if (Render::currentRenderer == Renderers::Citro2D || Render::currentRenderer == Renderers::GL2D) {
        mask->alphaPixels.resize(mask->width * mask->height, 0);

        for (int y = 0; y < (int)mask->height; y++) {
            for (int x = 0; x < (int)mask->width; x++) {
                const uint32_t px = pixels[(y * scaleFactor) * imgData.width + (x * scaleFactor)];
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                const uint8_t alpha = px & 0xFF;
#else
                const uint8_t alpha = (px >> 24) & 0xFF;
#endif
                if (alpha > 0) {
                    mask->alphaPixels[y * mask->width + x] = true;

                    const float dx = x - centerX;
                    const float dy = y - centerY;
                    const float distSq = dx * dx + dy * dy;
                    if (distSq > maxDistSq) maxDistSq = distSq;
                }
            }
        }

        free(imgData.pixels);
    } else {
        mask->image = imgFind->second;
        mask->imgScaleFactor = scaleFactor;

        for (int y = 0; y < (int)mask->height; y++) {
            for (int x = 0; x < (int)mask->width; x++) {
                if (imgFind->second->getAlphaAt(x * scaleFactor, y * scaleFactor) > 0) {
                    const float dx = x - centerX;
                    const float dy = y - centerY;
                    const float distSq = dx * dx + dy * dy;
                    if (distSq > maxDistSq) maxDistSq = distSq;
                }
            }
        }
    }

    mask->maxRadius = std::sqrt(maxDistSq) * mask->scaleFactor;
    return mask;
}

static bool isMaskStale(const CollisionMask &mask, const Costume &costume, const Sprite *sprite, float atLeast) {
    if (mask.checkedGeneration != Scratch::costumeImagesGeneration) {
        const auto it = Scratch::costumeImages.find(costume.fullName);
        mask.checkedImage = it == Scratch::costumeImages.end() ? nullptr : it->second.get();
        mask.checkedGeneration = Scratch::costumeImagesGeneration;
    }
    if (mask.checkedImage == nullptr) return false;
    if (mask.checkedImage != mask.cachedImagePtr) return true;
    if (mask.silhouetteScale > 0) return mask.silhouetteScale < atLeast || drawnSize(sprite) > mask.largestSize;
    return mask.checkedImage->getScale() != mask.sourceScale;
}

static const std::shared_ptr<CollisionMask> &getValidCollisionMask(Sprite *sprite, bool restoreColorData = false, float atLeast = 0.0f) {
    static const std::shared_ptr<CollisionMask> none;
    auto &costume = sprite->costumes[sprite->currentCostume];

    Costume *shared = nullptr;
    if (sprite->isClone && sprite->cloneOriginal && static_cast<size_t>(sprite->currentCostume) < sprite->cloneOriginal->costumes.size()) {
        Costume &originalCostume = sprite->cloneOriginal->costumes[sprite->currentCostume];
        if (originalCostume.fullName == costume.fullName) shared = &originalCostume;
    }

    if (shared && shared->collisionMask && shared->collisionMask != costume.collisionMask &&
        (!costume.collisionMask || shared->collisionMask->silhouetteScale > costume.collisionMask->silhouetteScale ||
         isMaskStale(*costume.collisionMask, costume, sprite, atLeast))) costume.collisionMask = shared->collisionMask;
    if (costume.collisionMask && !isMaskStale(*costume.collisionMask, costume, sprite, atLeast)) return costume.collisionMask;

    if (costume.collisionMask) atLeast = std::max(atLeast, costume.collisionMask->silhouetteScale);
    // A hidden sprite can still touch things, even after its costume was dropped to save memory.
    if (Scratch::costumeImages.count(costume.fullName) == 0) Scratch::loadCurrentCostumeImage(sprite);
    if (restoreColorData) {
        auto image = Scratch::costumeImages.find(costume.fullName);
        if (image != Scratch::costumeImages.end()) image->second->ensureColorData();
    }
    std::shared_ptr<CollisionMask> mask = collision::generateCollisionMask(sprite, bitmaskScaleFactor, atLeast);
    if (mask == nullptr) return none;
    if (shared) shared->collisionMask = mask;
    costume.collisionMask = mask;
    return costume.collisionMask;
}

static inline float drawnCoord(double position) { return static_cast<float>(std::floor(position + 0.5)); }

static void clipToStage(float &minX, float &maxX, float &minY, float &maxY) {
    const float halfWidth = Scratch::projectWidth / 2.0f;
    const float halfHeight = Scratch::projectHeight / 2.0f;
    minX = std::max(minX, -halfWidth);
    maxX = std::min(maxX, halfWidth);
    minY = std::max(minY, -halfHeight);
    maxY = std::min(maxY, halfHeight);
}

static inline float stretchXOf(const Sprite *sprite) { return std::max(std::abs(sprite->stretchX) * 0.01f, 1e-4f); }
static inline float stretchYOf(const Sprite *sprite) { return std::max(std::abs(sprite->stretchY) * 0.01f, 1e-4f); }

static float unstretchedHitRadius(const Sprite *sprite, const CollisionMask &mask) {
    if (sprite->mosaicEffect == 0.0f && sprite->pixelateEffect == 0.0f && sprite->whirlEffect == 0.0f && sprite->fisheyeEffect == 0.0f) return mask.maxRadius;

    const Costume &costume = sprite->costumes[sprite->currentCostume];
    const double reachX = std::max(costume.rotationCenterX, sprite->spriteWidthExact - costume.rotationCenterX);
    const double reachY = std::max(costume.rotationCenterY, sprite->spriteHeightExact - costume.rotationCenterY);
    return std::max(mask.maxRadius, static_cast<float>(std::sqrt(reachX * reachX + reachY * reachY)));
}

static float hitRadius(const Sprite *sprite, const CollisionMask &mask) {
    return unstretchedHitRadius(sprite, mask) * std::max(stretchXOf(sprite), stretchYOf(sprite));
}

static float touchRadius(const Sprite *sprite, const CollisionMask &mask, float size, bool linear) {
    const float scale = size / 100.0f;
    if (!exactShapes) return hitRadius(sprite, mask) * scale + (linear ? 2.0f : 0.0f);
    return (hitRadius(sprite, mask) + 4.5f * std::max(stretchXOf(sprite), stretchYOf(sprite))) * scale + 1.0f;
}

static void applyShapeEffects(const Sprite *sprite, float &localX, float &localY) {
    if (sprite->mosaicEffect == 0.0f && sprite->pixelateEffect == 0.0f && sprite->whirlEffect == 0.0f && sprite->fisheyeEffect == 0.0f) return;

    const Costume &costume = sprite->costumes[sprite->currentCostume];
    const double width = sprite->spriteWidthExact;
    const double height = sprite->spriteHeightExact;
    if (width <= 0.0 || height <= 0.0) return;

    double u = (localX + costume.rotationCenterX) / width;
    double v = 1.0 - (localY + costume.rotationCenterY) / height; // Scratch's texture space is y up
    if (u < 0.0 || u >= 1.0 || v < 0.0 || v >= 1.0) return;

    if (sprite->mosaicEffect != 0.0f) {
        const double mosaic = std::clamp(std::round((std::fabs(sprite->mosaicEffect) + 10.0) / 10.0), 1.0, 512.0);
        u = std::fmod(mosaic * u, 1.0);
        v = std::fmod(mosaic * v, 1.0);
    }

    if (sprite->pixelateEffect != 0.0f) {
        const Costume &c = costume;
        const double divisor = (c.isSVG || Scratch::bitmapHalfQuality) ? 1.0 : c.bitmapResolution;
        const double blocksX = (width / divisor) / (std::fabs(sprite->pixelateEffect) / 10.0);
        const double blocksY = (height / divisor) / (std::fabs(sprite->pixelateEffect) / 10.0);
        u = (std::floor(u * blocksX) + 0.5) / blocksX;
        v = (std::floor(v * blocksY) + 0.5) / blocksY;
    }

    if (sprite->whirlEffect != 0.0f) {
        const double whirl = -sprite->whirlEffect * M_PI / 180.0;
        const double offsetX = u - 0.5;
        const double offsetY = v - 0.5;
        const double magnitude = std::sqrt(offsetX * offsetX + offsetY * offsetY);
        const double factor = std::max(1.0 - magnitude / 0.5, 0.0);
        const double actual = whirl * factor * factor;
        const double sinWhirl = std::sin(actual);
        const double cosWhirl = std::cos(actual);
        u = cosWhirl * offsetX + sinWhirl * offsetY + 0.5;
        v = -sinWhirl * offsetX + cosWhirl * offsetY + 0.5;
    }

    if (sprite->fisheyeEffect != 0.0f) {
        const double fisheye = std::max(0.0, (sprite->fisheyeEffect + 100.0) / 100.0);
        const double vecX = (u - 0.5) / 0.5;
        const double vecY = (v - 0.5) / 0.5;
        const double length = std::sqrt(vecX * vecX + vecY * vecY);
        if (length > 0.0) {
            const double r = std::pow(std::min(length, 1.0), fisheye) * std::max(1.0, length);
            u = 0.5 + r * (vecX / length) * 0.5;
            v = 0.5 + r * (vecY / length) * 0.5;
        }
    }

    localX = static_cast<float>(u * width - costume.rotationCenterX);
    localY = static_cast<float>((1.0 - v) * height - costume.rotationCenterY);
}

static bool silhouettePixel(const CollisionMask &mask, const Sprite *sprite, float localX, float localY, float &outX, float &outY) {
    const Costume &costume = sprite->costumes[sprite->currentCostume];
    const float width = sprite->spriteWidthExact > 0.0f ? sprite->spriteWidthExact : static_cast<float>(sprite->spriteWidth);
    const float height = sprite->spriteHeightExact > 0.0f ? sprite->spriteHeightExact : static_cast<float>(sprite->spriteHeight);
    if (width <= 0.0f || height <= 0.0f || mask.width == 0 || mask.height == 0) return false;

    const float u = (localX + static_cast<float>(costume.rotationCenterX)) / width;
    const float v = (localY + static_cast<float>(costume.rotationCenterY)) / height;
    if (u < 0.0f || v < 0.0f) return false;

    outX = std::floor(u * static_cast<float>(mask.width - 1));
    outY = std::floor(v * static_cast<float>(mask.height - 1));
    return outX < static_cast<float>(mask.width) && outY < static_cast<float>(mask.height);
}

static bool touchesLinearly(const CollisionMask &mask, const Sprite *sprite) {
    if ((mask.silhouetteScale == 0 && mask.scaleFactor > 1.0f) || !sprite->costumes[sprite->currentCostume].isSVG) return false;
    if (sprite->mosaicEffect != 0.0f || sprite->pixelateEffect != 0.0f || sprite->whirlEffect != 0.0f || sprite->fisheyeEffect != 0.0f) return true;
    if (sprite->rotationStyle == Sprite::RotationStyle::ALL_AROUND && std::fmod(sprite->rotation, 90.0) != 0.0) return true;
    return std::abs(sprite->size * std::abs(sprite->stretchX) * 0.01 - 100.0) >= 1.0 ||
           std::abs(sprite->size * std::abs(sprite->stretchY) * 0.01 - 100.0) >= 1.0;
}

static bool silhouetteHit(const CollisionMask &mask, const Sprite *sprite, float localX, float localY, bool linear) {
    float x, y;
    if (!linear) return silhouettePixel(mask, sprite, localX, localY, x, y) && mask.getPixel(x, y);

    const Costume &costume = sprite->costumes[sprite->currentCostume];
    const float width = sprite->spriteWidthExact > 0.0f ? sprite->spriteWidthExact : static_cast<float>(sprite->spriteWidth);
    const float height = sprite->spriteHeightExact > 0.0f ? sprite->spriteHeightExact : static_cast<float>(sprite->spriteHeight);
    if (width <= 0.0f || height <= 0.0f || mask.width == 0 || mask.height == 0) return false;

    const int left = static_cast<int>(std::floor((localX + static_cast<float>(costume.rotationCenterX)) / width * static_cast<float>(mask.width - 1)));
    const int top = static_cast<int>(std::floor((localY + static_cast<float>(costume.rotationCenterY)) / height * static_cast<float>(mask.height - 1)));
    if (left < -1 || top < -1 || left >= static_cast<int>(mask.width) || top >= static_cast<int>(mask.height)) return false;
    return mask.getPixel(left, top) || mask.getPixel(left + 1, top) || mask.getPixel(left, top + 1) || mask.getPixel(left + 1, top + 1);
}

std::shared_ptr<CollisionMask> collision::currentMask(Sprite *sprite) {
    if (!sprite || sprite->currentCostume < 0 || sprite->currentCostume >= static_cast<int>(sprite->costumes.size())) return nullptr;
    return getValidCollisionMask(sprite);
}

static inline bool hasShapeEffects(const Sprite *sprite) {
    return sprite->mosaicEffect != 0.0f || sprite->pixelateEffect != 0.0f || sprite->whirlEffect != 0.0f || sprite->fisheyeEffect != 0.0f;
}

static double costumeUnit(const Sprite *sprite, const Costume &costume) {
#ifdef __XBOX__
    return sprite->size == 0 ? 1.0 : static_cast<double>(getEffectiveSpriteSize(sprite, costume)) / sprite->size;
#else
    return !costume.isSVG && !Scratch::bitmapHalfQuality ? 0.5 : 1.0;
#endif
}

struct DrawnMatrix {
    double m00, m01, m10, m11, m30, m31;

    DrawnMatrix(const Sprite *sprite, double originX, double originY) {
        const Costume &costume = sprite->costumes[sprite->currentCostume];
        const double unit = costumeUnit(sprite, costume);
        const bool isEmpty = costume.isSVG && sprite->spriteWidth > 0 && (sprite->spriteWidthExact <= 0.0f || sprite->spriteHeightExact <= 0.0f);
        const double width = (isEmpty || sprite->spriteWidthExact > 0.0f ? sprite->spriteWidthExact : sprite->spriteWidth) * unit;
        const double height = (isEmpty || sprite->spriteHeightExact > 0.0f ? sprite->spriteHeightExact : sprite->spriteHeight) * unit;
        const double rotationCenterX = isEmpty ? 0.0 : costume.rotationCenterX * unit;
        const double rotationCenterY = isEmpty ? 0.0 : costume.rotationCenterY * unit;
        const bool flipped = sprite->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && sprite->rotation < 0;
        const double scaleX = static_cast<float>(sprite->size * stretchXOf(sprite) * (flipped ? -1.0 : 1.0));
        const double scaleY = static_cast<float>(sprite->size * stretchYOf(sprite));
        const double direction = sprite->rotationStyle == Sprite::RotationStyle::ALL_AROUND ? sprite->rotation : 90.0;

        const double radians = (270.0 - direction) * M_PI / 180.0;
        const double cosine = static_cast<float>(std::cos(radians));
        const double sine = static_cast<float>(std::sin(radians));
        const double centerX = static_cast<float>((static_cast<float>(rotationCenterX) - width / 2) * scaleX / 100);
        const double centerY = static_cast<float>((static_cast<float>(rotationCenterY) - height / 2) * scaleY / 100 * -1);
        const double drawnWidth = static_cast<float>(width * scaleX / 100);
        const double drawnHeight = static_cast<float>(height * scaleY / 100);

        m00 = static_cast<float>(drawnWidth * cosine);
        m01 = static_cast<float>(drawnWidth * sine);
        m10 = static_cast<float>(drawnHeight * -sine);
        m11 = static_cast<float>(drawnHeight * cosine);
        m30 = static_cast<float>(cosine * centerX + -sine * centerY + originX);
        m31 = static_cast<float>(sine * centerX + cosine * centerY + originY);
    }
};

static bool touchArea(const Sprite *sprite, float radius, float &minX, float &maxX, float &minY, float &maxY) {
    const DrawnMatrix m(sprite, drawnCoord(sprite->xPosition), drawnCoord(sprite->yPosition));
    const double halfWidth = 0.5 * (std::abs(m.m00) + std::abs(m.m10));
    const double halfHeight = 0.5 * (std::abs(m.m01) + std::abs(m.m11));
    minX = m.m30 - halfWidth;
    maxX = m.m30 + halfWidth;
    minY = m.m31 - halfHeight;
    maxY = m.m31 + halfHeight;
    clipToStage(minX, maxX, minY, maxY);
    minX = std::floor(minX);
    maxX = std::ceil(maxX);
    minY = std::floor(minY);
    maxY = std::ceil(maxY);
    if (maxX <= minX || maxY <= minY) return false;

    const float x = drawnCoord(sprite->xPosition);
    const float y = drawnCoord(sprite->yPosition);
    minX = std::max(minX, std::floor(x - radius));
    maxX = std::min(maxX, std::ceil(x + radius));
    minY = std::max(minY, std::floor(y - radius));
    maxY = std::min(maxY, std::ceil(y + radius));
    return true;
}

class SilhouettePlacement {
  public:
    SilhouettePlacement(const CollisionMask &mask, const Sprite *sprite) : mask(mask), linear(touchesLinearly(mask, sprite)) {
        if (mask.width == 0 || mask.height == 0) return;

        const DrawnMatrix m(sprite, drawnCoord(sprite->xPosition), drawnCoord(sprite->yPosition));
        const double determinant = m.m00 * m.m11 - m.m10 * m.m01;
        if (determinant == 0 || !std::isfinite(determinant)) return;
        const double inverse = 1.0 / determinant;
        i00 = static_cast<float>(inverse * m.m11);
        i01 = static_cast<float>(inverse * -m.m01);
        i10 = static_cast<float>(inverse * -m.m10);
        i11 = static_cast<float>(inverse * m.m00);
        i30 = static_cast<float>(inverse * (m.m10 * m.m31 - m.m30 * m.m11));
        i31 = static_cast<float>(inverse * (m.m30 * m.m01 - m.m00 * m.m31));
        valid = true;
    }

    bool hit(double x, double y) const {
        double u, v;
        if (!locate(x, y, u, v)) return false;

        const int left = static_cast<int>(std::floor(u * (mask.width - 1)));
        const int top = static_cast<int>(std::floor(v * (mask.height - 1)));
        if (mask.getPixel(left, top)) return true;
        return linear && (mask.getPixel(left + 1, top) || mask.getPixel(left, top + 1) || mask.getPixel(left + 1, top + 1));
    }

    bool colorAt(double x, double y, uint8_t &r, uint8_t &g, uint8_t &b) const {
        double u, v;
        if (!locate(x, y, u, v) || u < 0 || v < 0 || u > 1 || v > 1) return false;
        return mask.getColor(static_cast<int>(std::floor(u * (mask.width - 1))), static_cast<int>(std::floor(v * (mask.height - 1))), r, g, b);
    }

  private:
    bool locate(double x, double y, double &u, double &v) const {
        if (!valid) return false;
        u = 0.5 - (x * i00 + y * i10 + i30);
        v = (x * i01 + y * i11 + i31) + 0.5;
        if (std::abs(u) < 1e-6) u = 0;
        if (std::abs(v) < 1e-6) v = 0;
        return u > -1 && v > -1 && u < 2 && v < 2;
    }

    const CollisionMask &mask;
    const bool linear;
    bool valid = false;
    double i00 = 0, i01 = 0, i10 = 0, i11 = 0, i30 = 0, i31 = 0;
};

bool collision::pointInSprite(Sprite *sprite, float x, float y) {
    if (!sprite) return false;

    auto &costume = sprite->costumes[sprite->currentCostume];
    std::shared_ptr<CollisionMask> mask = getValidCollisionMask(sprite);
    if (mask == nullptr) return false;

    const float dx = x - drawnCoord(sprite->xPosition);
    const float dy = y - drawnCoord(sprite->yPosition);
    const float distSq = dx * dx + dy * dy;
#ifdef __XBOX__
    const float spriteSize = getEffectiveSpriteSize(sprite, costume);
#else
    const float spriteSize = !costume.isSVG && !Scratch::bitmapHalfQuality ? sprite->size * 0.5f : sprite->size;
#endif

    const float scaledRadius = hitRadius(sprite, *mask) * (spriteSize / 100.0f) + 2.0f;
    if (distSq > (scaledRadius * scaledRadius)) {
        return false;
    }

    if (exactShapes && !hasShapeEffects(sprite)) return SilhouettePlacement(*mask, sprite).hit(x, y);

    const float rad = sprite->rotationStyle == Sprite::RotationStyle::ALL_AROUND ? Math::degreesToRadians(-(sprite->rotation - 90)) : 0;
    const float s_sin = std::sin(rad);
    const float s_cos = std::cos(rad);
    const float invSpriteScale = 100.0f / spriteSize;

    float localX = (dx * s_cos + dy * s_sin) * invSpriteScale / stretchXOf(sprite);
    const float localY = (dx * s_sin - dy * s_cos) * invSpriteScale / stretchYOf(sprite);

    if (sprite->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && sprite->rotation < 0)
        localX = -localX;

    float localYWarped = localY;
    applyShapeEffects(sprite, localX, localYWarped);

    return silhouetteHit(*mask, sprite, localX, localYWarped, touchesLinearly(*mask, sprite));
}

bool collision::spriteInSprite(Sprite *a, Sprite *b) {
    if (a == b) return false;

    auto &costumeA = a->costumes[a->currentCostume];
    std::shared_ptr<CollisionMask> maskA = getValidCollisionMask(a, false, 1.0f);
    if (maskA == nullptr) return false;

    auto &costumeB = b->costumes[b->currentCostume];
    std::shared_ptr<CollisionMask> maskB = getValidCollisionMask(b);
    if (maskB == nullptr) return false;

    const float dx = a->xPosition - b->xPosition;
    const float dy = a->yPosition - b->yPosition;
    const float distSq = dx * dx + dy * dy;

#ifdef __XBOX__
    const float aSize = getEffectiveSpriteSize(a, costumeA);
    const float bSize = getEffectiveSpriteSize(b, costumeB);
#else
    const float aSize = !costumeA.isSVG && !Scratch::bitmapHalfQuality ? a->size * 0.5f : a->size;
    const float bSize = !costumeB.isSVG && !Scratch::bitmapHalfQuality ? b->size * 0.5f : b->size;
#endif

    const bool linearA = touchesLinearly(*maskA, a);
    const bool linearB = touchesLinearly(*maskB, b);
    const float radiusA = touchRadius(a, *maskA, aSize, linearA);
    const float radiusB = touchRadius(b, *maskB, bSize, linearB);
    const float combinedRadius = radiusA + radiusB;

    if (distSq > (combinedRadius * combinedRadius)) return false;

    float overlapMinX, overlapMaxX, overlapMinY, overlapMaxY;
    if (exactShapes) {
        float otherMinX, otherMaxX, otherMinY, otherMaxY;
        if (!touchArea(a, radiusA, overlapMinX, overlapMaxX, overlapMinY, overlapMaxY) || !touchArea(b, radiusB, otherMinX, otherMaxX, otherMinY, otherMaxY)) return false;
        overlapMinX = std::max(overlapMinX, otherMinX);
        overlapMaxX = std::min(overlapMaxX, otherMaxX);
        overlapMinY = std::max(overlapMinY, otherMinY);
        overlapMaxY = std::min(overlapMaxY, otherMaxY);
    } else {
        overlapMinX = std::max(drawnCoord(a->xPosition) - radiusA, drawnCoord(b->xPosition) - radiusB);
        overlapMaxX = std::min(drawnCoord(a->xPosition) + radiusA, drawnCoord(b->xPosition) + radiusB);
        overlapMinY = std::max(drawnCoord(a->yPosition) - radiusA, drawnCoord(b->yPosition) - radiusB);
        overlapMaxY = std::min(drawnCoord(a->yPosition) + radiusA, drawnCoord(b->yPosition) + radiusB);
        clipToStage(overlapMinX, overlapMaxX, overlapMinY, overlapMaxY);
    }

    if (overlapMinX > overlapMaxX || overlapMinY > overlapMaxY) return false;

    const float radA = a->rotationStyle == Sprite::RotationStyle::ALL_AROUND
                           ? Math::degreesToRadians(-(a->rotation - 90))
                           : 0;
    const float sinA = std::sin(radA);
    const float cosA = std::cos(radA);
    const float spriteScaleA = aSize / 100.0f * stretchXOf(a);
    const float spriteScaleAY = aSize / 100.0f * stretchYOf(a);
    const float invScaleA = 1.0f / maskA->scaleFactor;
    const float flipA = (a->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && a->rotation < 0) ? -1.0f : 1.0f;

    const float radB = b->rotationStyle == Sprite::RotationStyle::ALL_AROUND
                           ? Math::degreesToRadians(-(b->rotation - 90))
                           : 0;
    const float sinB = std::sin(radB);
    const float cosB = std::cos(radB);
    const float spriteScaleB = bSize / 100.0f * stretchXOf(b);
    const float spriteScaleBY = bSize / 100.0f * stretchYOf(b);
    const float invScaleB = 1.0f / maskB->scaleFactor;
    const float flipB = (b->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && b->rotation < 0) ? -1.0f : 1.0f;

    // per-x increments for local coords
    const float stepXA = (cosA / spriteScaleA) * flipA;
    const float stepYA = (sinA / spriteScaleAY);
    const float stepXB = (cosB / spriteScaleB) * flipB;
    const float stepYB = (sinB / spriteScaleBY);

    const float radiusASq = radiusA * radiusA;
    const float radiusBSq = radiusB * radiusB;
    const float aX = drawnCoord(a->xPosition);
    const float aY = drawnCoord(a->yPosition);
    const float bX = drawnCoord(b->xPosition);
    const float bY = drawnCoord(b->yPosition);
    const float rcAX = costumeA.rotationCenterX;
    const float rcAY = costumeA.rotationCenterY;
    const float rcBX = costumeB.rotationCenterX;
    const float rcBY = costumeB.rotationCenterY;

    const float firstX = std::floor(overlapMinX);
    const float lastX = std::ceil(overlapMaxX);
    const float firstY = std::floor(overlapMinY);
    const float lastY = std::ceil(overlapMaxY);

    if (exactShapes && !hasShapeEffects(a) && !hasShapeEffects(b)) {
        const SilhouettePlacement placedA(*maskA, a), placedB(*maskB, b);
        for (float y = firstY; y <= lastY; y += 1.0f) {
            for (float x = firstX; x <= lastX; x += 1.0f)
                if (placedA.hit(x, y) && placedB.hit(x, y)) return true;
        }
        return false;
    }

    for (float y = firstY; y <= lastY; y += 1.0f) {
        const float dyA = y - aY;
        const float dyB = y - bY;
        const float dyASq = dyA * dyA;
        const float dyBSq = dyB * dyB;

        const float dxA0 = firstX - aX;
        const float dxB0 = firstX - bX;

        float localXA = ((dxA0 * cosA) - (-dyA) * sinA) / spriteScaleA * flipA;
        float localYA = (dxA0 * sinA + (-dyA) * cosA) / spriteScaleAY;
        float localXB = ((dxB0 * cosB) - (-dyB) * sinB) / spriteScaleB * flipB;
        float localYB = (dxB0 * sinB + (-dyB) * cosB) / spriteScaleBY;

        for (float x = firstX; x <= lastX; x += 1.0f) {
            const float dxA = x - aX;
            if ((dxA * dxA + dyASq) <= radiusASq) {
                float wXA = localXA;
                float wYA = localYA;
                applyShapeEffects(a, wXA, wYA);
                if (silhouetteHit(*maskA, a, wXA, wYA, linearA)) {
                    const float dxB = x - bX;
                    if ((dxB * dxB + dyBSq) <= radiusBSq) {
                        float wXB = localXB;
                        float wYB = localYB;
                        applyShapeEffects(b, wXB, wYB);
                        if (silhouetteHit(*maskB, b, wXB, wYB, linearB)) return true;
                    }
                }
            }
            localXA += stepXA;
            localYA += stepYA;
            localXB += stepXB;
            localYB += stepYB;
        }
    }
    return false;
}

static bool colorAt(Sprite *sprite, float x, float y, uint8_t &outR, uint8_t &outG, uint8_t &outB) {
    auto &costume = sprite->costumes[sprite->currentCostume];
    std::shared_ptr<CollisionMask> mask = getValidCollisionMask(sprite, true);
    if (mask == nullptr) return false;

    const float dx = x - sprite->xPosition;
    const float dy = y - sprite->yPosition;
    const float distSq = dx * dx + dy * dy;
#ifdef __XBOX__
    const float spriteSize = getEffectiveSpriteSize(sprite, costume);
#else
    const float spriteSize = !costume.isSVG && !Scratch::bitmapHalfQuality ? sprite->size * 0.5f : sprite->size;
#endif

    const float scaledRadius = hitRadius(sprite, *mask) * (spriteSize / 100.0f);
    if (distSq > (scaledRadius * scaledRadius)) return false;

    const float rad = sprite->rotationStyle == Sprite::RotationStyle::ALL_AROUND ? Math::degreesToRadians(-(sprite->rotation - 90)) : 0;
    const float s_sin = std::sin(rad);
    const float s_cos = std::cos(rad);
    const float invSpriteScale = 100.0f / spriteSize;

    float localX = (dx * s_cos + dy * s_sin) * invSpriteScale / stretchXOf(sprite);
    float localY = (dx * s_sin - dy * s_cos) * invSpriteScale / stretchYOf(sprite);

    if (sprite->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && sprite->rotation < 0)
        localX = -localX;

    float localYWarped = localY;
    applyShapeEffects(sprite, localX, localYWarped);
    localY = localYWarped;

#ifdef __XBOX__
    // Alpha collision grids may skip every other source pixel. Color sensing
    // must sample the actual texel, matching the pen canvas, rather than snap
    // to that reduced grid. NXDK roundf also rounds -0.5 to zero, which made a
    // query one unit outside a backdrop read its first colored column.
    const auto &image = mask->image;
    if (!image || !image->ensureColorData()) return false;
    const int px = static_cast<int>(std::floor((localX + costume.rotationCenterX) * mask->sourceScale));
    const int py = static_cast<int>(std::floor((localY + costume.rotationCenterY) * mask->sourceScale));
    if (px < 0 || py < 0 || px >= image->getPixelWidth() || py >= image->getPixelHeight() || image->getAlphaAt(px, py) == 0) return false;
    image->getColorAt(px, py, outR, outG, outB);
#else
    float finalX, finalY;
    if (!silhouettePixel(*mask, sprite, localX, localY, finalX, finalY)) return false;
    {
        const float height = sprite->spriteHeightExact > 0.0f ? sprite->spriteHeightExact : static_cast<float>(sprite->spriteHeight);
        if (localY + static_cast<float>(costume.rotationCenterY) >= height) return false;
    }
    if (!mask->getColor(static_cast<int>(finalX), static_cast<int>(finalY), outR, outG, outB)) return false;
#endif
    ScratchColorTransform(sprite->colorEffect, sprite->brightnessEffect).apply(outR, outG, outB);
    return true;
}

static bool colorArea(const Sprite *sprite, float radius, float &minX, float &maxX, float &minY, float &maxY) {
    if (exactShapes) return touchArea(sprite, radius, minX, maxX, minY, maxY);
    minX = std::floor(drawnCoord(sprite->xPosition) - radius);
    maxX = std::ceil(drawnCoord(sprite->xPosition) + radius);
    minY = std::floor(drawnCoord(sprite->yPosition) - radius);
    maxY = std::ceil(drawnCoord(sprite->yPosition) + radius);
    clipToStage(minX, maxX, minY, maxY);
    return true;
}

static std::vector<Sprite *> colorEnvironment(Sprite *self, float selfRadius) {
    std::vector<Sprite *> environment;
    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *candidate = *it;
        if (candidate == self || !candidate->visible || candidate->ghostEffect >= 100.0f) continue;
        const auto &mask = getValidCollisionMask(candidate, true);
        if (!mask) continue;
#ifdef __XBOX__
        const float size = getEffectiveSpriteSize(candidate, candidate->costumes[candidate->currentCostume]);
#else
        const auto &costume = candidate->costumes[candidate->currentCostume];
        const float size = !costume.isSVG && !Scratch::bitmapHalfQuality ? candidate->size * 0.5f : candidate->size;
#endif
        const float radius = selfRadius + touchRadius(candidate, *mask, size, false);
        const float dx = candidate->xPosition - self->xPosition;
        const float dy = candidate->yPosition - self->yPosition;
        // The pixel samplers reject points outside these same circles. Cull
        // disjoint candidates once per query, keeping their compositing order.
        if (dx * dx + dy * dy <= radius * radius) environment.push_back(candidate);
    }
    return environment;
}

static bool sampleScratchPen(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    const float u = x / Scratch::projectWidth + 0.5f;
    const float v = 0.5f - y / Scratch::projectHeight;
    return globalRenderer && globalRenderer->samplePenColor(x - u, y + v, r, g, b, a);
}

static bool environmentColorAt(const std::vector<Sprite *> &environment, float x, float y,
                               uint8_t &r, uint8_t &g, uint8_t &b) {
    float accR = 255, accG = 255, accB = 255, accAlpha = 1;
    bool penApplied = false;
    auto compositePen = [&]() {
        penApplied = true;
        uint8_t pr, pg, pb, pa;
        if (!sampleScratchPen(x, y, pr, pg, pb, pa)) return;
        const float alpha = pa / 255.0f;
        // Render-target RGB already contains alpha. Applying it again would
        // darken translucent pen strokes and stamps a second time.
        accR = pr + accR * (1 - alpha);
        accG = pg + accG * (1 - alpha);
        accB = pb + accB * (1 - alpha);
        accAlpha = alpha + accAlpha * (1 - alpha);
    };

    for (Sprite *candidate : environment) {
        if (!candidate->isStage && !penApplied) compositePen();
        uint8_t cr, cg, cb;
        if (colorAt(candidate, x, y, cr, cg, cb)) {
            const float ghostAlpha = 1.0f - std::clamp(candidate->ghostEffect, 0.0, 100.0) / 100.0f;
            accR = cr * ghostAlpha + accR * (1 - ghostAlpha);
            accG = cg * ghostAlpha + accG * (1 - ghostAlpha);
            accB = cb * ghostAlpha + accB * (1 - ghostAlpha);
            accAlpha = ghostAlpha + accAlpha * (1 - ghostAlpha);
        }
        if (candidate->isStage && !penApplied) compositePen();
    }
    if (!penApplied) compositePen();

    if (accAlpha <= 0.0f) return false;

    r = static_cast<uint8_t>(std::clamp(std::round(accR), 0.0f, 255.0f));
    g = static_cast<uint8_t>(std::clamp(std::round(accG), 0.0f, 255.0f));
    b = static_cast<uint8_t>(std::clamp(std::round(accB), 0.0f, 255.0f));
    return true;
}

static bool scratchColorMatches(uint8_t ar, uint8_t ag, uint8_t ab, uint8_t br, uint8_t bg, uint8_t bb) {
    return (ar & 0xF8) == (br & 0xF8) && (ag & 0xF8) == (bg & 0xF8) && (ab & 0xF0) == (bb & 0xF0);
}

static bool scratchMaskMatches(uint8_t ar, uint8_t ag, uint8_t ab, uint8_t br, uint8_t bg, uint8_t bb) {
    return (ar & 0xFC) == (br & 0xFC) && (ag & 0xFC) == (bg & 0xFC) && (ab & 0xFC) == (bb & 0xFC);
}

struct ColorQuery {
    Sprite *sprite;
    CollisionMask *mask;
    float invSpriteScaleX;
    float invSpriteScaleY;
    float radiusWorld;
    float sinR;
    float cosR;
    float rcX;
    float rcY;
    float width;
    float height;
    bool flipLR;
    bool hasShapeEffects;
    bool linear;
    std::optional<SilhouettePlacement> placement;
};

static ColorQuery prepareColorQuery(Sprite *s, const std::shared_ptr<CollisionMask> &mask) {
    ColorQuery q;
    q.sprite = s;
    q.mask = mask.get();
    const auto &c = s->costumes[s->currentCostume];
#ifdef __XBOX__
    const float spriteSize = getEffectiveSpriteSize(s, c);
#else
    const float spriteSize = !c.isSVG && !Scratch::bitmapHalfQuality ? s->size * 0.5f : s->size;
#endif
    q.invSpriteScaleX = 100.0f / (spriteSize * stretchXOf(s));
    q.invSpriteScaleY = 100.0f / (spriteSize * stretchYOf(s));
    q.linear = touchesLinearly(*mask, s);
    q.radiusWorld = touchRadius(s, *mask, spriteSize, q.linear);
    const float rad = s->rotationStyle == Sprite::RotationStyle::ALL_AROUND
                          ? Math::degreesToRadians(-(s->rotation - 90))
                          : 0.0f;
    q.sinR = std::sin(rad);
    q.cosR = std::cos(rad);
    q.flipLR = (s->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && s->rotation < 0);
    q.hasShapeEffects = (s->mosaicEffect != 0.0f || s->pixelateEffect != 0.0f ||
                         s->whirlEffect != 0.0f || s->fisheyeEffect != 0.0f);
    q.width = s->spriteWidthExact > 0.0f ? s->spriteWidthExact : (float)s->spriteWidth;
    q.height = s->spriteHeightExact > 0.0f ? s->spriteHeightExact : (float)s->spriteHeight;
    q.rcX = (float)c.rotationCenterX;
    q.rcY = (float)c.rotationCenterY;
    if (exactShapes && !q.hasShapeEffects) q.placement.emplace(*mask, s);
    return q;
}

static inline bool queryHit(const ColorQuery &q, float x, float y) {
    const float dx = x - drawnCoord(q.sprite->xPosition);
    const float dy = y - drawnCoord(q.sprite->yPosition);
    if (dx * dx + dy * dy > q.radiusWorld * q.radiusWorld) return false;
    if (q.placement) return q.placement->hit(x, y);
    float localX = (dx * q.cosR + dy * q.sinR) * q.invSpriteScaleX;
    const float localY = (dx * q.sinR - dy * q.cosR) * q.invSpriteScaleY;
    if (q.flipLR) localX = -localX;
    return silhouetteHit(*q.mask, q.sprite, localX, localY, q.linear);
}

static inline bool queryColorAt(const ColorQuery &q, float x, float y, uint8_t &r, uint8_t &g, uint8_t &b) {
    const float dx = x - drawnCoord(q.sprite->xPosition);
    const float dy = y - drawnCoord(q.sprite->yPosition);
    if (dx * dx + dy * dy > q.radiusWorld * q.radiusWorld) return false;
    if (q.placement) {
        if (!q.placement->colorAt(x, y, r, g, b)) return false;
        ScratchColorTransform(q.sprite->colorEffect, q.sprite->brightnessEffect).apply(r, g, b);
        return true;
    }
    float localX = (dx * q.cosR + dy * q.sinR) * q.invSpriteScaleX;
    float localY = (dx * q.sinR - dy * q.cosR) * q.invSpriteScaleY;
    if (q.flipLR) localX = -localX;
    if (q.hasShapeEffects) applyShapeEffects(q.sprite, localX, localY);
    if (q.mask->width == 0 || q.mask->height == 0) return false;
    const float u = (localX + q.rcX) / q.width;
    const float v = (localY + q.rcY) / q.height;
    if (u < 0.0f || v < 0.0f) return false;
    const int fx = (int)std::floor(u * (float)(q.mask->width - 1));
    const int fy = (int)std::floor(v * (float)(q.mask->height - 1));
    if (fx >= (int)q.mask->width || fy >= (int)q.mask->height) return false;
    if (!q.mask->getColor(fx, fy, r, g, b)) return false;
    ScratchColorTransform(q.sprite->colorEffect, q.sprite->brightnessEffect).apply(r, g, b);
    return true;
}

static bool environmentColorAtPrepared(const std::vector<ColorQuery> &env, float x, float y,
                                       uint8_t &r, uint8_t &g, uint8_t &b) {
    float accR = 0, accG = 0, accB = 0, through = 1;
    auto composite = [&](float lr, float lg, float lb, float alpha) {
        accR = std::nearbyint(accR + lr * through);
        accG = std::nearbyint(accG + lg * through);
        accB = std::nearbyint(accB + lb * through);
        through *= 1.0f - alpha;
    };
    bool penApplied = false;
    auto compositePen = [&]() {
        penApplied = true;
        uint8_t pr, pg, pb, pa;
        if (sampleScratchPen(x, y, pr, pg, pb, pa)) composite(pr, pg, pb, pa / 255.0f);
    };
    for (auto it = env.rbegin(); it != env.rend() && through > 0.0f; ++it) {
        const ColorQuery &q = *it;
        if (q.sprite->isStage && !penApplied) compositePen();
        uint8_t cr, cg, cb;
        if (through > 0.0f && queryColorAt(q, x, y, cr, cg, cb)) {
            const float ghost = 1.0f - std::clamp(q.sprite->ghostEffect, 0.0, 100.0) / 100.0f;
            composite(std::nearbyint(cr * ghost), std::nearbyint(cg * ghost), std::nearbyint(cb * ghost), std::nearbyint(255.0f * ghost) / 255.0f);
        }
    }
    if (!penApplied && through > 0.0f) compositePen();
    composite(255, 255, 255, 1);

    r = static_cast<uint8_t>(std::clamp(accR, 0.0f, 255.0f));
    g = static_cast<uint8_t>(std::clamp(accG, 0.0f, 255.0f));
    b = static_cast<uint8_t>(std::clamp(accB, 0.0f, 255.0f));
    return true;
}

bool collision::isTouchingColor(Sprite *sprite, uint8_t r, uint8_t g, uint8_t b) {
    auto &costume = sprite->costumes[sprite->currentCostume];
    std::shared_ptr<CollisionMask> mask = getValidCollisionMask(sprite, true, 1.0f);
    if (mask == nullptr) return false;

    const ColorQuery outer = prepareColorQuery(sprite, mask);
    const float scaledRadius = outer.radiusWorld;
    float minX, maxX, minY, maxY;
    if (!colorArea(sprite, scaledRadius, minX, maxX, minY, maxY)) return false;
    const auto environment = colorEnvironment(sprite, scaledRadius);
    std::vector<ColorQuery> envQ;
    envQ.reserve(environment.size());
    for (Sprite *c : environment) {
        const auto &cm = getValidCollisionMask(c, true);
        if (!cm) continue;
        envQ.push_back(prepareColorQuery(c, cm));
    }

    if (globalRenderer) {
        globalRenderer->penColorIdleFrames = 0;
        globalRenderer->preparePenColorQuery(minX - 1, minY, maxX, maxY + 1);
    }

    uint8_t er, eg, eb;
    for (float y = minY; y <= maxY; y += 1.0f) {
        for (float x = minX; x <= maxX; x += 1.0f) {
            if (!queryHit(outer, x, y)) continue;
            if (environmentColorAtPrepared(envQ, x, y, er, eg, eb) && scratchColorMatches(er, eg, eb, r, g, b)) {
                return true;
            }
        }
    }
    return false;
}

bool collision::colorIsTouchingColor(Sprite *sprite, uint8_t maskR, uint8_t maskG, uint8_t maskB,
                                     uint8_t targetR, uint8_t targetG, uint8_t targetB) {
    auto &costume = sprite->costumes[sprite->currentCostume];
    std::shared_ptr<CollisionMask> mask = getValidCollisionMask(sprite, true, 1.0f);
    if (mask == nullptr) return false;

    const ColorQuery outer = prepareColorQuery(sprite, mask);
    const float scaledRadius = outer.radiusWorld;
    float minX, maxX, minY, maxY;
    if (!colorArea(sprite, scaledRadius, minX, maxX, minY, maxY)) return false;
    const auto environment = colorEnvironment(sprite, scaledRadius);
    std::vector<ColorQuery> envQ;
    envQ.reserve(environment.size());
    for (Sprite *c : environment) {
        const auto &cm = getValidCollisionMask(c, true);
        if (!cm) continue;
        envQ.push_back(prepareColorQuery(c, cm));
    }

    if (globalRenderer) {
        globalRenderer->penColorIdleFrames = 0;
        globalRenderer->preparePenColorQuery(minX - 1, minY, maxX, maxY + 1);
    }

    uint8_t sr, sg, sb, er, eg, eb;
    for (float y = minY; y <= maxY; y += 1.0f) {
        for (float x = minX; x <= maxX; x += 1.0f) {
            if (!queryColorAt(outer, x, y, sr, sg, sb)) continue;
            if (!scratchMaskMatches(sr, sg, sb, maskR, maskG, maskB)) continue;
            if (environmentColorAtPrepared(envQ, x, y, er, eg, eb) && scratchColorMatches(er, eg, eb, targetR, targetG, targetB)) {
                return true;
            }
        }
    }
    return false;
}

bool collision::spriteOnEdge(Sprite *sprite) {
    const AABB box = getDrawnBounds(sprite);
    const float halfWidth = Scratch::projectWidth / 2.0f;
    const float halfHeight = Scratch::projectHeight / 2.0f;
    return box.left < -halfWidth || box.right > halfWidth || box.top > halfHeight || box.bottom < -halfHeight;
}

collision::AABB collision::getSpriteBounds(Sprite *sprite) {
    float x = sprite->xPosition;
    float y = sprite->yPosition;

#ifdef __XBOX__
    const float spriteSize = getEffectiveSpriteSize(sprite, sprite->costumes[sprite->currentCostume]);
#else
    const float spriteSize = !sprite->costumes[sprite->currentCostume].isSVG && !Scratch::bitmapHalfQuality ? sprite->size * 0.5f : sprite->size;
#endif
    float scale = spriteSize * 0.01f;
    const float scaleX = scale * stretchXOf(sprite);
    const float scaleY = scale * stretchYOf(sprite);

    int rotCenterX = sprite->costumes[sprite->currentCostume].rotationCenterX;
    int rotCenterY = sprite->costumes[sprite->currentCostume].rotationCenterY;

    float offsetX = (sprite->spriteWidth / 2.0f) - rotCenterX;
    float offsetY = (sprite->spriteHeight / 2.0f) - rotCenterY;

    offsetX *= scaleX;
    offsetY *= scaleY;

    if (sprite->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && sprite->rotation < 0)
        offsetX = -offsetX;

    float finalX = x + offsetX;
    float finalY = y - offsetY;

    float halfW = (sprite->spriteWidth * scaleX) / 2.0f;
    float halfH = (sprite->spriteHeight * scaleY) / 2.0f;

    return {
        finalX - halfW,
        finalX + halfW,
        finalY + halfH,
        finalY - halfH};
}

collision::ExactBounds collision::getFenceBounds(Sprite *sprite, double originX, double originY) {
    const DrawnMatrix m(sprite, originX, originY);
    const double x = std::abs(0.5 * m.m00) + std::abs(0.5 * m.m10);
    const double y = std::abs(0.5 * m.m01) + std::abs(0.5 * m.m11);
    return {m.m30 - x, m.m30 + x, m.m31 + y, m.m31 - y};
}

collision::AABB collision::getFenceBounds(Sprite *sprite) {
    const ExactBounds bounds = getFenceBounds(sprite, sprite->xPosition, sprite->yPosition);
    return {static_cast<float>(bounds.left), static_cast<float>(bounds.right), static_cast<float>(bounds.top), static_cast<float>(bounds.bottom)};
}

static void buildOutline(const CollisionMask &mask, float width, float height, float step) {
    mask.outline.clear();
    mask.outlineStep = step;
    const int columns = static_cast<int>(width / step);
    const int rows = static_cast<int>(height / step);
    const auto opaque = [&](int column, int row) {
        return mask.getPixel(static_cast<int>((column + 0.5f) * step / mask.scaleFactor),
                             static_cast<int>((row + 0.5f) * step / mask.scaleFactor));
    };
    for (int row = 0; row < rows; row++) {
        int first = 0;
        while (first < columns && !opaque(first, row))
            first++;
        if (first == columns) continue;
        int last = columns - 1;
        while (last > first && !opaque(last, row))
            last--;
        mask.outline.emplace_back((first + 0.5f) * step, (row + 0.5f) * step);
        if (last != first) mask.outline.emplace_back((last + 0.5f) * step, (row + 0.5f) * step);
    }
}

collision::AABB collision::getDrawnBounds(Sprite *sprite) {
    if (!Scratch::accurateCollision) return getFenceBounds(sprite);

    const float shiftX = drawnCoord(sprite->xPosition) - static_cast<float>(sprite->xPosition);
    const float shiftY = drawnCoord(sprite->yPosition) - static_cast<float>(sprite->yPosition);
    AABB box = getFenceBounds(sprite);
    box.left += shiftX;
    box.right += shiftX;
    box.top += shiftY;
    box.bottom += shiftY;

    const bool shapeEffects = sprite->fisheyeEffect != 0.0f || sprite->whirlEffect != 0.0f || sprite->pixelateEffect != 0.0f || sprite->mosaicEffect != 0.0f;
    if (!sprite->visible || shapeEffects) return box;
    const std::shared_ptr<CollisionMask> mask = getValidCollisionMask(sprite);
    if (mask == nullptr || mask->scaleFactor <= 0) return box;

    const Costume &costume = sprite->costumes[sprite->currentCostume];
#ifdef __XBOX__
    const double spriteSize = getEffectiveSpriteSize(sprite, costume);
#else
    const double spriteSize = !costume.isSVG && !Scratch::bitmapHalfQuality ? sprite->size * 0.5 : sprite->size;
#endif
    const float step = spriteSize == sprite->size ? 1.0f : 2.0f;
    if (mask->outlineStep != step) buildOutline(*mask, sprite->spriteWidthExact, sprite->spriteHeightExact, step);
    if (mask->outline.empty()) return box;

    const double scaleX = spriteSize * 0.01 * stretchXOf(sprite);
    const double scaleY = spriteSize * 0.01 * stretchYOf(sprite);
    const bool flip = sprite->rotationStyle == Sprite::RotationStyle::LEFT_RIGHT && sprite->rotation < 0;
    double rotSin = 0.0;
    double rotCos = 1.0;
    if (sprite->rotationStyle == Sprite::RotationStyle::ALL_AROUND) {
        const double radians = Math::degreesToRadians(90.0 - sprite->rotation);
        rotSin = std::sin(radians);
        rotCos = std::cos(radians);
    }

    double minX = std::numeric_limits<double>::infinity(), maxX = -minX, minY = minX, maxY = -minX;
    for (const auto &point : mask->outline) {
        double localX = (point.first - costume.rotationCenterX) * scaleX;
        const double localY = (costume.rotationCenterY - point.second) * scaleY;
        if (flip) localX = -localX;
        const double x = localX * rotCos - localY * rotSin;
        const double y = localX * rotSin + localY * rotCos;
        minX = std::min(minX, x);
        maxX = std::max(maxX, x);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
    }

    const float originX = drawnCoord(sprite->xPosition);
    const float originY = drawnCoord(sprite->yPosition);
    return {
        static_cast<float>(originX + minX),
        static_cast<float>(originX + maxX),
        static_cast<float>(originY + maxY),
        static_cast<float>(originY + minY)};
}

bool collision::pointInSpriteFast(Sprite *sprite, float x, float y) {
    AABB box = getSpriteBounds(sprite);

    return (x >= box.left && x <= box.right &&
            y >= box.bottom && y <= box.top);
}

bool collision::spriteInSpriteFast(Sprite *a, Sprite *b) {
    AABB boxA = getSpriteBounds(a);
    AABB boxB = getSpriteBounds(b);

    return (boxA.left <= boxB.right) &&
           (boxA.right >= boxB.left) &&
           (boxA.bottom <= boxB.top) &&
           (boxA.top >= boxB.bottom);
}

bool collision::spriteOnEdgeFast(Sprite *sprite) {
    AABB box = getSpriteBounds(sprite);

    const float rightEdge = Scratch::projectWidth / 2.0f;
    const float leftEdge = -rightEdge;
    const float topEdge = Scratch::projectHeight / 2.0f;
    const float bottomEdge = -topEdge;

    return (box.right >= rightEdge) ||
           (box.left <= leftEdge) ||
           (box.top >= topEdge) ||
           (box.bottom <= bottomEdge);
}
