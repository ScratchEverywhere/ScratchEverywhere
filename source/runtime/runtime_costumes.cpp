#include "runtime.hpp"
#include "unzip.hpp"
#include <algorithm>
#include <cmath>
#include <extension_assets.hpp>
#include <image.hpp>
#include <image_geometry.hpp>
#include <log.hpp>
#include <math.hpp>
#include <renderer.hpp>
#include <replay.hpp>
#include <set>
#include <string_view>
#include <unordered_set>
#include <vector>
#ifdef RENDERER_XBOX360
#include <os.hpp>
#include <platforms/xbox360/frame_times.hpp>
#include <textured_quad_xbox360.hpp>
#endif

namespace {
#ifdef RENDERER_XBOX360
// The memory monitor only runs between frames, but one script can stamp through hundreds of
// costumes without yielding. Leave room for decoding, the texture upload and the heap.
constexpr size_t kCostumeLoadHeadroom = 48 * 1024 * 1024;

void makeRoomForCostume() {
    OS::MemoryStats stats;
    if (OS::getMemoryStats(stats) && stats.availableBytes < kCostumeLoadHeadroom) Scratch::freeUnusedCostumeImages();
}
#endif

void applyImageGeometry(Sprite *sprite, Costume &costume, Image &image) {
    sprite->spriteWidth = image.getWidth();
    sprite->spriteHeight = image.getHeight();
    sprite->spriteWidthExact = image.getExactWidth();
    sprite->spriteHeightExact = image.getExactHeight();
    const auto offset = image.getSVGViewOffset();
    ImageGeometry::updateRotationCenter(costume.rotationCenterX, costume.imageViewOffsetX, offset.first, sprite->spriteWidthExact / 2.0);
    ImageGeometry::updateRotationCenter(costume.rotationCenterY, costume.imageViewOffsetY, offset.second, sprite->spriteHeightExact / 2.0);
    sprite->centerOutsideImage = costume.rotationCenterX < 0 || costume.rotationCenterX > sprite->spriteWidthExact ||
                                 costume.rotationCenterY < 0 || costume.rotationCenterY > sprite->spriteHeightExact;
}
} // namespace

#ifdef __XBOX__
static bool s_costumeCacheDirty = true;
#endif

void Scratch::switchCostume(Sprite *sprite, double costumeIndex) {
    sprite->currentCostume = static_cast<int>(Math::wrapIndex(Math::jsRound(costumeIndex), sprite->costumes.size()));

#ifdef __XBOX__
    s_costumeCacheDirty = true;
#endif

#ifdef __XBOX__
    if (costumeImages.size() >= (sprites.size() + 2)) {
        freeUnusedCostumeImages();
    }
#endif

    loadCurrentCostumeImage(sprite);

    if (sprite->visible) Scratch::forceRedraw = true;
}

void Scratch::loadCurrentCostumeImage(Sprite *sprite) {
    static const std::string missingCostumeName = "SE__Missingno";
    Costume &costume = sprite->costumes[sprite->currentCostume];
    const std::string &costumeName = costume.fullName;

    sprite->renderInfo.oldX = -999999.0f;
    sprite->renderInfo.oldY = -999999.0f;

    const int screenWidth = Render::getWidth();
    const int screenHeight = Render::renderMode == Render::BOTH_SCREENS ? 480 : Render::getHeight();

    struct StageBackdropLoadGuard {
        Renderer *renderer;
        bool active;
        StageBackdropLoadGuard(Renderer *r, bool isStage) : renderer(r), active(r && isStage) {
            if (active) renderer->setLoadingStageBackdrop(true);
        }
        ~StageBackdropLoadGuard() {
            if (active) renderer->setLoadingStageBackdrop(false);
        }
    } stageBackdropGuard(Render::getGlobalRenderer(), sprite->isStage);

    auto it = costumeImages.find(costumeName);
    const auto missing = costumeImages.find(missingCostumeName);
    if (costumeName != missingCostumeName && it != costumeImages.end() && missing != costumeImages.end() &&
        it->second == missing->second && failedCostumeImages.count(costumeName) == 0) {
        // A temporary allocation failure must not turn its placeholder into a
        // successful cache hit on the next explicit costume-load request.
        costumeImages.erase(it);
        costumeImagesGeneration++;
        it = costumeImages.end();
    }
    if (it != costumeImages.end()) {
        float cachedScale = (sprite->size / 100);
        cachedScale *= std::min(static_cast<float>(screenWidth) / Scratch::projectWidth, static_cast<float>(screenHeight) / Scratch::projectHeight);

        const float oldScale = it->second->getScale();

        auto potentialError = it->second->resizeSVG(cachedScale);
        if (!potentialError.has_value()) Log::logWarning("Error resizing SVG: " + costume.id);

        applyImageGeometry(sprite, costume, *it->second);

        if (it->second->getScale() != oldScale) {
            costume.collisionMask = nullptr;
        }
        sprite->currentCostumeImage = it->second.get();
        return;
    }

    if (failedCostumeImages.count(costumeName) != 0) {
        const std::string &missingName = missingCostumeName;
        const auto missingIt = costumeImages.find(missingName);
        if (missingIt != costumeImages.end()) {
            costumeImages[costumeName] = missingIt->second;
            costumeImagesGeneration++;
            sprite->spriteWidth = missingIt->second->getWidth();
            sprite->spriteHeight = missingIt->second->getHeight();
            sprite->spriteWidthExact = missingIt->second->getExactWidth();
            sprite->spriteHeightExact = missingIt->second->getExactHeight();
            sprite->currentCostumeImage = missingIt->second.get();
        }
        return;
    }

    Replay::DrawScope drawTime;

    std::shared_ptr<Image> image;

#ifdef __XBOX__
    if (costumeImages.size() >= (sprites.size() + 2)) {
        freeUnusedCostumeImages();
    }
#endif
#ifdef RENDERER_XBOX360
    const Xbox360FrameTimeScope loadTime(xbox360FrameTimes.costumesUs);
    ++xbox360FrameTimes.costumes;
    makeRoomForCostume();
#endif

    auto onErr = [&](std::string error) -> bool {
        const std::string &missingName = missingCostumeName;
        // Allocation failures surface under several wordings ("Failed to allocate SVG pixels buffer",
        // "LunaSVG failed to render SVG to bitmap" when plutovg cannot get its surface, ...). All of them are memory
        // pressure, not a broken asset, so they must not blacklist the costume forever in failedCostumeImages.
        const bool transient = error.find("emory") != std::string::npos || error.find("outofmem") != std::string::npos ||
                               error.find("llocate") != std::string::npos || error.find("llocation") != std::string::npos ||
                               error.find("failed to render SVG") != std::string::npos;
        if (failedCostumeImages.count(costumeName) == 0) {
            Log::logWarning("Failed to load image: " + costumeName + ": " + error);
            if (!transient) failedCostumeImages.insert(costumeName);
        }

        const auto missingIt = costumeImages.find(missingName);
        if (missingIt != costumeImages.end()) {
            image = missingIt->second;
            return true;
        }

        freeUnusedCostumeImages();
        auto img = createImageFromFile("gfx/ingame/missing.png", false, false, 1.0);
        if (img.has_value()) {
            costumeImages[missingName] = img.value();
            costumeImagesGeneration++;
            image = img.value();
            sprite->currentCostumeImage = image.get();
            return true;
        } else {
            Log::logWarning("Failed to load missing image texture: " + img.error());
        }

        sprite->spriteWidth = 0;
        sprite->spriteHeight = 0;
        sprite->spriteWidthExact = 0.0f;
        sprite->spriteHeightExact = 0.0f;
        sprite->currentCostumeImage = nullptr;
        return false;
    };

    float scale = Scratch::highQualitySvgs ? (sprite->size / 100) : 1.0f;
    scale *= std::min(static_cast<float>(screenWidth) / Scratch::projectWidth, static_cast<float>(screenHeight) / Scratch::projectHeight);
    const bool shouldDownscale = bitmapHalfQuality && costume.bitmapResolution == 2;

    if (projectType == ProjectType::UNZIPPED) {
        auto imageOrErr = createImageFromFile(costumeName, true, shouldDownscale, scale);
#if defined(__XBOX__) || defined(__XBOX360__)
        if (!imageOrErr.has_value()) {
            freeUnusedCostumeImages();
            imageOrErr = createImageFromFile(costumeName, true, shouldDownscale, scale);
        }
#endif
        if (!imageOrErr.has_value()) {
            if (!onErr(imageOrErr.error()))
                return;
        } else
            image = imageOrErr.value();
    } else {
#ifdef __XBOX__
        auto imageOrErr = createImageFromZip(costumeName, Unzip::zipArchive ? Unzip::zipArchive.get() : nullptr, shouldDownscale, scale);
        if (!imageOrErr.has_value()) {
            freeUnusedCostumeImages();
            imageOrErr = createImageFromZip(costumeName, Unzip::zipArchive ? Unzip::zipArchive.get() : nullptr, shouldDownscale, scale);
        }
#else
        auto imageOrErr = createImageFromZip(costumeName, Scratch::sb3InRam ? Unzip::zipArchive.get() : nullptr, shouldDownscale, scale);
#ifdef __XBOX360__
        if (!imageOrErr.has_value()) {
            freeUnusedCostumeImages();
            imageOrErr = createImageFromZip(costumeName, Scratch::sb3InRam ? Unzip::zipArchive.get() : nullptr, shouldDownscale, scale);
        }
#endif
#endif
        if (!imageOrErr.has_value()) {
            if (!onErr(imageOrErr.error()))
                return;
        } else
            image = imageOrErr.value();
    }

    if (image) {
        applyImageGeometry(sprite, costume, *image);

        costumeImages[costumeName] = image;
        costumeImagesGeneration++;
#ifdef __XBOX__
        s_costumeCacheDirty = true;
#endif
#ifdef __XBOX__
        if (sprite->isStage) {
            image->freePixels();
        }
#endif
        sprite->currentCostumeImage = image.get();
    }
}

void Scratch::flushCostumeImages() {
    Render::freeUnusedPenColor();

    static std::vector<std::string_view> activeCostumes;
    activeCostumes.clear();
    activeCostumes.reserve(sprites.size());
    for (Sprite *sprite : sprites) {
        if (sprite->currentCostume >= 0 && (size_t)sprite->currentCostume < sprite->costumes.size()) {
            activeCostumes.push_back(sprite->costumes[sprite->currentCostume].fullName);
        }
    }
    std::sort(activeCostumes.begin(), activeCostumes.end());

    std::vector<std::string> toDelete;
    for (auto &[id, img] : costumeImages) {
        if (id == "SE__Missingno" || std::binary_search(activeCostumes.begin(), activeCostumes.end(), std::string_view(id))) continue;
        img->freeTimer--;
        if (img->freeTimer <= 0) toDelete.push_back(id);
    }

#ifdef __XBOX__
    if (!toDelete.empty()) {
        std::unordered_set<std::string> deletingSet(toDelete.begin(), toDelete.end());
        for (Sprite *sprite : sprites) {
            for (auto &costume : sprite->costumes) {
                if (deletingSet.count(costume.fullName)) {
                    costume.collisionMask = nullptr;
                }
            }
        }
    }
#endif

    for (const std::string &id : toDelete) {
        costumeImages.erase(id);
        costumeImagesGeneration++;
    }
}

void Scratch::freeUnusedCostumeImages(const Image *keep, bool evictHidden) {
#ifdef __XBOX__
    if (!s_costumeCacheDirty && keep == nullptr && !evictHidden) return;
#endif
    std::unordered_set<std::string> activeCostumes;
    activeCostumes.reserve(sprites.size() + 1);
    activeCostumes.insert("SE__Missingno");
    // An allocation retry may evict inactive costumes while the current image is still
    // building its GPU texture. Never free that image's CPU pixels out from under it.
    if (keep) {
        for (const auto &[id, img] : costumeImages) {
            if (img.get() == keep) activeCostumes.insert(id);
        }
    }
    for (Sprite *sprite : sprites) {
        if (evictHidden && !sprite->visible && !sprite->isStage) continue;
        if (sprite->currentCostume >= 0 && (size_t)sprite->currentCostume < sprite->costumes.size()) {
            activeCostumes.insert(sprite->costumes[sprite->currentCostume].fullName);
        }
    }

    std::vector<std::string> toDelete;
    for (auto &[id, img] : costumeImages) {
        if (id == "SE__Missingno") continue;
        if (!activeCostumes.count(id)) {
            toDelete.push_back(id);
        }
    }

#ifdef __XBOX__
    if (!toDelete.empty()) {
        std::unordered_set<std::string> deletingSet(toDelete.begin(), toDelete.end());
        for (Sprite *sprite : sprites) {
            for (auto &costume : sprite->costumes) {
                if (deletingSet.count(costume.fullName)) {
                    costume.collisionMask = nullptr;
                }
            }
        }
    }
#endif

    for (const std::string &id : toDelete) {
        costumeImages.erase(id);
        costumeImagesGeneration++;
    }
#ifdef __XBOX__
    s_costumeCacheDirty = false;
#endif
#ifdef RENDERER_XBOX360
    // Callers free costumes because they need the memory now, not once the frame ends.
    if (!toDelete.empty()) TexturedQuadXbox360::collectRetired(true);
#endif
}

bool Scratch::releaseProjectArchive() {
    if (!sb3InRam || !Unzip::zipArchive || projectType == ProjectType::EMBEDDED || Unzip::filePath.empty()) return false;

    const size_t bytes = Unzip::zipBuffer.capacity();
    ExtensionAssets::forgetArchive();
    Unzip::zipArchive.reset();
    Unzip::zipBuffer.clear();
    Unzip::zipBuffer.shrink_to_fit();
    sb3InRam = false;
    Log::log("Released the in-RAM project archive (" + std::to_string(bytes / 1024) + " KB); assets now load from the file.");
    return true;
}

void Scratch::reclaimMemory(bool hard) {
    std::unordered_set<std::string> currentCostumes;
    currentCostumes.reserve(sprites.size() + 1);
    for (Sprite *sprite : sprites) {
        if (sprite->currentCostume >= 0 && (size_t)sprite->currentCostume < sprite->costumes.size()) {
            currentCostumes.insert(sprite->costumes[sprite->currentCostume].fullName);
        }
    }
    constexpr unsigned int softFreeTimer = 60;
    for (auto &[id, img] : costumeImages) {
        if (id == "SE__Missingno" || currentCostumes.count(id)) continue;
        if (img->freeTimer > softFreeTimer) img->freeTimer = softFreeTimer;
        img->releaseColorData();
    }

    if (hard) freeUnusedCostumeImages(nullptr, true);
}
