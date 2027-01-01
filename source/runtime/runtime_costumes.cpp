#include "runtime.hpp"
#include "unzip.hpp"
#include <algorithm>
#include <cmath>
#include <extension_assets.hpp>
#include <functional>
#include <image.hpp>
#include <image_geometry.hpp>
#include <log.hpp>
#include <math.hpp>
#include <memory_monitor.hpp>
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
    if (!OS::getMemoryStats(stats) || stats.availableBytes >= kCostumeLoadHeadroom) return;
    // Free some extra, so that the next few costumes don't each have to do this again.
    Scratch::freeCostumeImages(kCostumeLoadHeadroom - stats.availableBytes + kCostumeLoadHeadroom / 4);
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

uint32_t s_frame = 0;

const std::string *currentCostumeName(const Sprite *sprite) {
    if (sprite->currentCostume < 0 || static_cast<size_t>(sprite->currentCostume) >= sprite->costumes.size()) return nullptr;
    return &sprite->costumes[sprite->currentCostume].fullName;
}

bool canTryCostume(const std::string &name) {
    if (Scratch::failedCostumeImages.count(name)) return false;
    const auto it = Scratch::costumeRetries.find(name);
    return it == Scratch::costumeRetries.end() || static_cast<int32_t>(s_frame - it->second.frame) >= 0;
}

void delayRetry(const std::string &name) {
    constexpr uint32_t longestDelay = 600;
    Scratch::CostumeRetry &retry = Scratch::costumeRetries[name];
    retry.delay = std::min(retry.delay * 2, longestDelay);
    retry.frame = s_frame + retry.delay;
}

void dropCostumeImages(const std::unordered_set<std::string> &names) {
    if (names.empty()) return;
    const auto missing = Scratch::costumeImages.find("SE__Missingno");
    std::unordered_set<const Image *> dropped;
    for (const std::string &name : names) {
        const auto it = Scratch::costumeImages.find(name);
        // Costumes that failed to load all share the placeholder, which stays.
        if (it != Scratch::costumeImages.end() && (missing == Scratch::costumeImages.end() || it->second != missing->second)) dropped.insert(it->second.get());
    }
    for (Sprite *sprite : Scratch::sprites) {
        // A mask shares ownership of its image, and is rebuilt with the next one anyway.
        for (auto &costume : sprite->costumes)
            if (costume.collisionMask && names.count(costume.fullName)) costume.collisionMask = nullptr;
        if (dropped.count(sprite->currentCostumeImage)) sprite->currentCostumeImage = nullptr;
    }
    for (const std::string &name : names)
        Scratch::costumeImages.erase(name);
    Scratch::costumeImagesGeneration++;
}

struct RankedCostume {
    const std::string *name;
    CostumeRanking::Candidate rank;
};

/** Every costume image that no visible sprite is wearing, the first to drop at the front */
std::vector<RankedCostume> rankUnusedCostumes(bool includeHidden) {
    std::unordered_set<std::string_view> worn, wornHidden;
    for (const Sprite *sprite : Scratch::sprites) {
        const std::string *name = currentCostumeName(sprite);
        if (name) (sprite->visible || sprite->isStage || !includeHidden ? worn : wornHidden).insert(*name);
    }

    const auto missing = Scratch::costumeImages.find("SE__Missingno");
    std::vector<RankedCostume> ranked;
    for (const auto &[name, image] : Scratch::costumeImages) {
        if (name == "SE__Missingno" || worn.count(name)) continue;
        CostumeRanking::Candidate rank;
        if (missing == Scratch::costumeImages.end() || image != missing->second) rank.bytes = image->cpuBytes() + image->gpuBytes();
        rank.idleFrames = s_frame - image->usage.lastFrame;
        rank.uses = image->usage.count;
        rank.slowToReload = image->slowToReload();
        rank.hidden = wornHidden.count(name) != 0;
        ranked.push_back({&name, rank});
    }
    std::sort(ranked.begin(), ranked.end(), [](const RankedCostume &a, const RankedCostume &b) { return CostumeRanking::dropsBefore(a.rank, b.rank); });
    return ranked;
}
} // namespace

#ifdef __XBOX__
static bool s_costumeCacheDirty = true;

// Keeps about one image per sprite, plus the best of the rest.
static void limitCostumeCount() {
    const size_t limit = Scratch::sprites.size() + 2;
    if (!s_costumeCacheDirty || Scratch::costumeImages.size() < limit) return;
    const size_t target = limit - 1 - limit / 8;
    std::unordered_set<std::string> names;
    for (const RankedCostume &costume : rankUnusedCostumes(false)) {
        if (Scratch::costumeImages.size() - names.size() <= target) break;
        names.insert(*costume.name);
    }
    dropCostumeImages(names);
}
#endif

void Scratch::switchCostume(Sprite *sprite, double costumeIndex) {
    sprite->currentCostume = static_cast<int>(Math::wrapIndex(Math::jsRound(costumeIndex), sprite->costumes.size()));

#ifdef __XBOX__
    s_costumeCacheDirty = true;
#endif

#ifdef __XBOX__
    limitCostumeCount();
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

    auto it = costumeImages.find(costumeName);
    const auto missing = costumeImages.find(missingCostumeName);
    if (costumeName != missingCostumeName && it != costumeImages.end() && missing != costumeImages.end() &&
        it->second == missing->second && canTryCostume(costumeName)) {
        // A temporary allocation failure must not turn its placeholder into a
        // successful cache hit on the next explicit costume-load request.
        costumeImages.erase(it);
        costumeImagesGeneration++;
        it = costumeImages.end();
    }
    if (it != costumeImages.end()) {
        it->second->usage.lastFrame = s_frame;
        it->second->usage.count++;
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

    if (missing != costumeImages.end() && !canTryCostume(costumeName)) {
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
    bool loaded = true;

#ifdef __XBOX__
    limitCostumeCount();
#endif
#ifdef RENDERER_XBOX360
    const Xbox360FrameTimeScope loadTime(xbox360FrameTimes.costumesUs);
    ++xbox360FrameTimes.costumes;
    makeRoomForCostume();
#endif

    auto onErr = [&](std::string error) -> bool {
        const std::string &missingName = missingCostumeName;
        loaded = false;
        // Allocation failures surface under several wordings ("Failed to allocate SVG pixels buffer",
        // "LunaSVG failed to render SVG to bitmap" when plutovg cannot get its surface, ...). All of them are memory
        // pressure, not a broken asset, so they must not blacklist the costume forever in failedCostumeImages.
        const bool transient = error.find("emory") != std::string::npos || error.find("outofmem") != std::string::npos ||
                               error.find("llocate") != std::string::npos || error.find("llocation") != std::string::npos ||
                               error.find("failed to render SVG") != std::string::npos;
        if (failedCostumeImages.count(costumeName) == 0) {
            Log::logWarning("Failed to load image: " + costumeName + ": " + error);
            if (!transient) failedCostumeImages.insert(costumeName);
            else delayRetry(costumeName);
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
        image->usage.lastFrame = s_frame;
        image->usage.count++;

        costumeImages[costumeName] = image;
        costumeImagesGeneration++;
        if (loaded) Scratch::costumeRetries.erase(costumeName);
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

// Running out of memory leaves sprites with the placeholder. Tries them again now and then, one costume at a time.
static void retryMissingCostumes() {
    static uint32_t nextFrame = 0;
    const auto it = Scratch::costumeImages.find("SE__Missingno");
    if (it == Scratch::costumeImages.end() || static_cast<int32_t>(s_frame - nextFrame) < 0) return;
    const Image *missing = it->second.get();

    std::string name;
    for (const Sprite *sprite : Scratch::sprites) {
        const std::string *current = currentCostumeName(sprite);
        if (!sprite->visible || sprite->currentCostumeImage != missing || !current || !canTryCostume(*current)) continue;
        name = *current;
        break;
    }
    if (name.empty()) return;

    const auto load = [&] {
        for (Sprite *sprite : Scratch::sprites) {
            const std::string *current = currentCostumeName(sprite);
            if (!current || *current != name) continue;
            Scratch::loadCurrentCostumeImage(sprite);
            if (!sprite->currentCostumeImage || sprite->currentCostumeImage == missing) return false;
        }
        return true;
    };
    bool loaded = load();
    if (!loaded && Scratch::lowerImageQuality(1) > 0) {
        Scratch::costumeRetries.clear(); // there may be room for all of them now
        loaded = load();
    }
    nextFrame = s_frame + (loaded ? 1 : 30);
    Scratch::forceRedraw = true;
}

void Scratch::flushCostumeImages() {
    Render::freeUnusedPenColor();
    s_frame++;

    static std::vector<std::string_view> activeCostumes;
    activeCostumes.clear();
    activeCostumes.reserve(sprites.size());
    for (const Sprite *sprite : sprites) {
        const std::string *name = currentCostumeName(sprite);
        if (!name) continue;
        activeCostumes.push_back(*name);
        if (sprite->visible && sprite->currentCostumeImage) sprite->currentCostumeImage->usage.lastFrame = s_frame;
    }
    std::sort(activeCostumes.begin(), activeCostumes.end());

    std::unordered_set<std::string> expired;
    for (auto &[id, img] : costumeImages) {
        if (id == "SE__Missingno") continue;
        if (std::binary_search(activeCostumes.begin(), activeCostumes.end(), std::string_view(id))) {
            img->freeTimer = img->maxFreeTimer;
        } else if (img->freeTimer <= 1) expired.insert(id);
        else img->freeTimer--;
    }
    dropCostumeImages(expired);
    retryMissingCostumes();
}

void Scratch::freeUnusedCostumeImages(const Image *keep, bool evictHidden) {
#ifdef __XBOX__
    if (!s_costumeCacheDirty && keep == nullptr && !evictHidden) return;
#endif
    std::unordered_set<std::string> active;
    active.reserve(sprites.size() + 1);
    active.insert("SE__Missingno");
    // An allocation retry may evict inactive costumes while the current image is still
    // building its GPU texture. Never free that image's CPU pixels out from under it.
    if (keep) {
        for (const auto &[id, img] : costumeImages) {
            if (img.get() == keep) active.insert(id);
        }
    }
    for (const Sprite *sprite : sprites) {
        if (evictHidden && !sprite->visible && !sprite->isStage) continue;
        if (const std::string *name = currentCostumeName(sprite)) active.insert(*name);
    }

    std::unordered_set<std::string> unused;
    for (const auto &[id, img] : costumeImages)
        if (!active.count(id)) unused.insert(id);
    dropCostumeImages(unused);
#ifdef __XBOX__
    s_costumeCacheDirty = false;
#endif
#ifdef RENDERER_XBOX360
    // Callers free costumes because they need the memory now, not once the frame ends.
    if (!unused.empty()) TexturedQuadXbox360::collectRetired(true);
#endif
}

size_t Scratch::freeCostumeImages(size_t bytes, bool evictHidden, uint32_t minIdleFrames) {
    std::unordered_set<std::string> names;
    size_t freed = 0;
    for (const RankedCostume &costume : rankUnusedCostumes(evictHidden)) {
        if (freed >= bytes) break;
        if (costume.rank.idleFrames < minIdleFrames) continue;
        freed += costume.rank.bytes;
        names.insert(*costume.name);
    }
    dropCostumeImages(names);
#ifdef RENDERER_XBOX360
    if (!names.empty()) TexturedQuadXbox360::collectRetired(true);
#endif
    return freed;
}

// Loads images above the current quality again, the largest first, until `bytes` are freed. Only does as many as it has
// to, because each takes a while.
static size_t shrinkImages(size_t bytes) {
    std::vector<std::pair<size_t, std::string>> images;
    for (const auto &[name, image] : Scratch::costumeImages)
        if (name != "SE__Missingno" && image->getQuality() > Scratch::textureQuality) images.emplace_back(image->gpuBytes() + image->cpuBytes(), name);
    std::sort(images.begin(), images.end(), std::greater<>());

    size_t freed = 0;
    for (const auto &[size, name] : images) {
        if (freed >= bytes) break;
        dropCostumeImages({name});
        for (Sprite *sprite : Scratch::sprites) {
            const std::string *current = currentCostumeName(sprite);
            if (current && *current == name && (sprite->visible || sprite->isStage)) Scratch::loadCurrentCostumeImage(sprite);
        }
        const auto it = Scratch::costumeImages.find(name);
        const size_t now = it == Scratch::costumeImages.end() ? 0 : it->second->gpuBytes() + it->second->cpuBytes();
        if (now > size / 4 * 3) break; // the rest are smaller, and as good as compressed already
        freed += size - now;
    }
    return freed;
}

size_t Scratch::lowerImageQuality(size_t bytes) {
    size_t freed = shrinkImages(bytes);
    while (freed < bytes && textureQuality > Image::lowestUsefulQuality()) {
#ifdef __XBOX__
        textureQuality = Image::lowestUsefulQuality(); // Medium is no smaller than High on a 128 MB console
#else
        textureQuality--;
#endif
        qualityLowered = true;
        Log::log("Lowering image quality to save memory.");
        freed += shrinkImages(bytes - freed);
    }
    if (freed > 0) forceRedraw = true;
    return freed;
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
    OS::MemoryStats stats;
    size_t needed = OS::getMemoryStats(stats) ? MemoryMonitor::bytesOverLimit(stats, MemoryMonitor::defaultThresholds()) : 0;
    if (hard) {
        // Hidden sprites only give up their costumes when everything unused wasn't enough.
        size_t freed = freeCostumeImages(SIZE_MAX);
        if (freed < needed) freed += freeCostumeImages(needed - freed, true);
        if (freed < needed && smartQuality) lowerImageQuality(needed - freed);
        return;
    }

    std::unordered_set<std::string_view> worn;
    for (const Sprite *sprite : sprites)
        if (const std::string *name = currentCostumeName(sprite)) worn.insert(*name);
    for (auto &[id, img] : costumeImages) {
        if (id == "SE__Missingno" || worn.count(id)) continue;
        const size_t before = img->cpuBytes();
        img->releaseColorData();
        needed -= std::min(needed, before - std::min(before, img->cpuBytes()));
    }
    // An animation would only have to load its frames again straight away.
    constexpr uint32_t recentFrames = 60;
    if (needed > 0) freeCostumeImages(needed, false, recentFrames);
}
