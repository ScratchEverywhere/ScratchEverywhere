#include "runtime.hpp"
#ifdef SE_SMART_TEXTURES
#include "runtime/texture_manager.hpp"
#endif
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

namespace {
void applyImageGeometry(Sprite *sprite, Costume &costume, Image &image) {
    sprite->spriteWidth = image.getWidth();
    sprite->spriteHeight = image.getHeight();
    sprite->spriteWidthExact = image.getExactWidth();
    sprite->spriteHeightExact = image.getExactHeight();
    const auto offset = image.getSVGViewOffset();
    ImageGeometry::updateRotationCenter(costume.rotationCenterX, costume.imageViewOffsetX, offset.first, sprite->spriteWidthExact / 2.0);
    ImageGeometry::updateRotationCenter(costume.rotationCenterY, costume.imageViewOffsetY, offset.second, sprite->spriteHeightExact / 2.0);
}

bool isExperimentalTexturePolicyActive() {
#ifdef SE_SMART_TEXTURES
    const auto &cfg = se::globalTextureManager().config();
    if (cfg.policyMode == se::ResidencyPolicyMode::Legacy) return false;
#if defined(RENDERER_XBOX)
    if (Render::currentRenderer == Renderers::Xbox) return cfg.enableExperimentalXbox;
#endif
#if defined(RENDERER_XBOX360)
    if (Render::currentRenderer == Renderers::Xbox360) return cfg.enableExperimentalXbox360;
#endif
    return cfg.enableExperimentalXbox || cfg.enableExperimentalXbox360;
#else
    return false;
#endif
}

#ifdef SE_SMART_TEXTURES
void syncCostumePinsAndRoles() {
    auto &mgr = se::globalTextureManager();
    for (const auto &[id, _] : Scratch::costumeImages) {
        mgr.setPinFlags(id, se::TEXTURE_PIN_ACTIVE_DISPLAY, false);
        if (id == "SE__Missingno") {
            mgr.setPinFlags(id, se::TEXTURE_PIN_SYSTEM, true);
        }
    }
    for (Sprite *sprite : Scratch::sprites) {
        if (!sprite || sprite->currentCostume < 0 || static_cast<size_t>(sprite->currentCostume) >= sprite->costumes.size()) continue;
        const std::string &id = sprite->costumes[sprite->currentCostume].fullName;
        const se::AssetRole role = sprite->isStage
                                       ? se::AssetRole::Backdrop
                                       : (sprite->visible ? se::AssetRole::VisibleSpriteCurrent : se::AssetRole::HiddenSpriteCurrent);
        mgr.setAssetRole(id, role);
        mgr.setPinFlags(id, se::TEXTURE_PIN_ACTIVE_DISPLAY, true);
    }
}

void enforceExperimentalBudgets(const std::string &protectedId = "") {
    if (!isExperimentalTexturePolicyActive()) return;
    syncCostumePinsAndRoles();
    auto &mgr = se::globalTextureManager();
    if (mgr.backend()) {
        mgr.enforceBackendBudgets(protectedId);
        return;
    }
    mgr.enforceBudgets(
        [](const std::string &assetId, se::TextureAssetEntry &) {
            auto it = Scratch::costumeImages.find(assetId);
            if (it != Scratch::costumeImages.end() && it->second) {
                it->second->releaseGpuResource();
            }
        },
        [](const std::string &assetId, se::TextureAssetEntry &entry) {
            if ((entry.pinMask & se::TEXTURE_PIN_PEN_OR_COLLISION) != 0) return;
            auto it = Scratch::costumeImages.find(assetId);
            if (it == Scratch::costumeImages.end() || !it->second) return;
            if (it->second->compressAndReleaseCpuPixels()) return;
            // Fallback CPU reclaim when compression is disabled or selective policy declines:
            // only drop raw pixels if the image can restore from GPU/cache/reload source cleanly.
            if (it->second->canReloadColorData() || it->second->getGpuResidentBytes() > 0) {
                it->second->releaseCpuPixelsPreserveAlpha();
            }
        },
        protectedId);
}
#else
void enforceExperimentalBudgets(const std::string & = "") {}
#endif
} // namespace

#ifdef __XBOX__
static bool s_costumeCacheDirty = true;
#endif

void Scratch::switchCostume(Sprite *sprite, double costumeIndex) {
    const int previousCostume = sprite->currentCostume;
    costumeIndex = Math::jsRound(costumeIndex);
    sprite->currentCostume = std::isfinite(costumeIndex) ? (costumeIndex - std::floor(costumeIndex / sprite->costumes.size()) * sprite->costumes.size()) : 0;
    if (sprite->isStage && previousCostume != sprite->currentCostume &&
        sprite->currentCostume >= 0 && static_cast<size_t>(sprite->currentCostume) < sprite->costumes.size()) {
#ifdef SE_SMART_TEXTURES
        se::globalTextureManager().onSceneTransition(sprite->costumes[sprite->currentCostume].fullName);
#endif
    }

#ifdef __XBOX__
    s_costumeCacheDirty = true;
#endif

#ifdef __XBOX__
    if (!isExperimentalTexturePolicyActive() && costumeImages.size() >= (sprites.size() + 2)) {
        freeUnusedCostumeImages();
    }
#endif

    loadCurrentCostumeImage(sprite);

#ifdef SE_SMART_TEXTURES
    if (isExperimentalTexturePolicyActive() && se::globalTextureManager().config().enableSpeculativePreload) {
        std::vector<std::string> costumeIds;
        costumeIds.reserve(sprite->costumes.size());
        for (const auto &c : sprite->costumes) costumeIds.push_back(c.fullName);
        se::globalTextureManager().scheduleSequentialLookahead(sprite->name, costumeIds, static_cast<uint32_t>(sprite->currentCostume));
    }
#endif

    if (sprite->visible) Scratch::forceRedraw = true;
}

void Scratch::loadCurrentCostumeImage(Sprite *sprite) {
    Costume &costume = sprite->costumes[sprite->currentCostume];
    const std::string &costumeName = costume.fullName;

    sprite->renderInfo.oldX = -999999.0f;
    sprite->renderInfo.oldY = -999999.0f;

    const int screenWidth = Render::getWidth();
    const int screenHeight = Render::renderMode == Render::BOTH_SCREENS ? 480 : Render::getHeight();

    auto it = costumeImages.find(costumeName);
    if (it != costumeImages.end()) {
#ifdef SE_SMART_TEXTURES
        const bool gpuHit = !isExperimentalTexturePolicyActive() || it->second->getGpuResidentBytes() > 0;
        se::globalTextureManager().recordAccess(costumeName, gpuHit);
        if (!gpuHit) {
            it->second->restoreGpuResource();
            enforceExperimentalBudgets(costumeName);
        }
#endif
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

#ifdef SE_SMART_TEXTURES
    se::globalTextureManager().recordAccess(costumeName, false);
#endif

    if (failedCostumeImages.count(costumeName) != 0) {
        const std::string missingName = "SE__Missingno";
        const auto missingIt = costumeImages.find(missingName);
        if (missingIt != costumeImages.end()) {
            costumeImages[costumeName] = missingIt->second;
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
    if (!isExperimentalTexturePolicyActive() && costumeImages.size() >= (sprites.size() + 2)) {
        freeUnusedCostumeImages();
    }
#endif

    auto onErr = [&](std::string error) -> bool {
        const std::string missingName = "SE__Missingno";
        // Allocation failures surface under several wordings ("Failed to allocate SVG pixels buffer",
        // "LunaSVG failed to render SVG to bitmap" when plutovg cannot get its surface, ...). All of them are memory
        // pressure, not a broken asset, so they must not blacklist the costume forever in failedCostumeImages.
        const bool transient = error.find("emory") != std::string::npos || error.find("outofmem") != std::string::npos ||
                               error.find("llocate") != std::string::npos || error.find("failed to render SVG") != std::string::npos;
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

    float scale = (sprite->size / 100);
    scale *= std::min(static_cast<float>(screenWidth) / Scratch::projectWidth, static_cast<float>(screenHeight) / Scratch::projectHeight);
    const bool shouldDownscale = bitmapHalfQuality && costume.bitmapResolution == 2;

    if (projectType == ProjectType::UNZIPPED) {
        auto imageOrErr = createImageFromFile(costumeName, true, shouldDownscale, scale);
#ifdef __XBOX__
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
        enforceExperimentalBudgets(costumeName);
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
#ifdef SE_SMART_TEXTURES
    auto &mgr = se::globalTextureManager();
    mgr.advanceTick();
    if (mgr.config().logIntervalFrames > 0 && (mgr.telemetry().tick % mgr.config().logIntervalFrames) == 0) {
        Log::log(mgr.formatTelemetryLine("interval"));
    }
    if (isExperimentalTexturePolicyActive()) {
        enforceExperimentalBudgets();
        if (mgr.config().enablePreload) {
            mgr.runPreloadStep([](const se::PreloadRequest &req) {
                if (Scratch::costumeImages.find(req.assetId) != Scratch::costumeImages.end()) return false;
                const int screenWidth = Render::getWidth();
                const int screenHeight = Render::renderMode == Render::BOTH_SCREENS ? 480 : Render::getHeight();
                const float scale = (projectWidth > 0 && projectHeight > 0)
                                        ? std::min(static_cast<float>(screenWidth) / projectWidth, static_cast<float>(screenHeight) / projectHeight)
                                        : 1.0f;
                auto res = (projectType == ProjectType::UNZIPPED)
                               ? createImageFromFile(req.assetId, true, false, scale)
                               : createImageFromZip(req.assetId, Unzip::zipArchive ? Unzip::zipArchive.get() : nullptr, false, scale);
                if (!res.has_value()) return false;
                Scratch::costumeImages[req.assetId] = res.value();
                return true;
            });
        }
        return;
    }
#endif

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
    }
#ifdef __XBOX__
    s_costumeCacheDirty = false;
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
