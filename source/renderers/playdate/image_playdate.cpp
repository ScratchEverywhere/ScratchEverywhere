#include "image_playdate.hpp"
#include "gfx_playdate.hpp"
#include "nonstd/expected.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem.hpp>
#include <os.hpp>
#include <vector>

namespace {
bool isAssetName(const std::string &name);
}

Image_Playdate::Image_Playdate(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {640, 480};
    if (fromScratchProject) dither = PlaydateGfx::projectDither();

    if (fromScratchProject && loadFromCache(filePath, true, nullptr, bitmapHalfQuality, scale)) return;
    const std::string assetName = filePath;

    const auto initResult = init(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
    else if (fromScratchProject) saveToCache(assetName, scale);
}

Image_Playdate::Image_Playdate(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {640, 480};
    if (isAssetName(filePath)) dither = PlaydateGfx::projectDither();

    if (loadFromCache(filePath, false, zip, bitmapHalfQuality, scale)) return;
    const std::string assetName = filePath;

    const auto initResult = init(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
    else saveToCache(assetName, scale);
}

namespace {
constexpr uint32_t CacheMagic = 0x32494553; // "SEI2"; bump when the dithering or the format changes

struct CacheHeader {
    uint32_t magic;
    int32_t width, height, rowBytes;
    float scale, logicalWidth, logicalHeight, viewX, viewY;
    uint8_t logicalSizeKnown, isSVG, isOpaque, smooth;
};

bool isAssetName(const std::string &name) {
    const size_t dot = name.find('.');
    if (dot != 32) return false;
    for (size_t i = 0; i < 32; i++)
        if (!std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
    return true;
}
} // namespace

std::string Image_Playdate::cachePath(const std::string &name, bool halfQuality, float scale) const {
    return OS::getScratchFolderLocation() + "cache/images/" + name + (halfQuality ? ".h" : ".f") + std::to_string(static_cast<int>(std::lround(scale * 1000.0f))) + PlaydateGfx::ditherCacheSuffix(dither);
}

bool Image_Playdate::loadFromCache(const std::string &name, bool fromProject, ZipArchive *zip, bool halfQuality, float scale) {
    cacheable = isAssetName(name);
    cacheHalfQuality = halfQuality;
    if (!cacheable) return false;

    FILE *f = std::fopen(cachePath(name, halfQuality, scale).c_str(), "rb");
    if (!f) return false;

    const auto *gfx = se_pd->graphics;
    CacheHeader header;
    bool ok = std::fread(&header, sizeof(header), 1, f) == 1 && header.magic == CacheMagic && header.width > 0 && header.height > 0 &&
              header.width <= static_cast<int>(maxTextureSize.first) * 2 && header.height <= static_cast<int>(maxTextureSize.second) * 2;
    LCDBitmap *loaded = nullptr;
    if (ok) {
        loaded = gfx->newBitmap(header.width, header.height, kColorClear);
        ok = loaded != nullptr;
    }
    uint8_t *mask = nullptr, *data = nullptr;
    if (ok) {
        int width, height, rowBytes;
        gfx->getBitmapData(loaded, &width, &height, &rowBytes, &mask, &data);
        const size_t bytes = static_cast<size_t>(rowBytes) * height;
        ok = data && mask && rowBytes == header.rowBytes &&
             std::fread(data, 1, bytes, f) == bytes && std::fread(mask, 1, bytes, f) == bytes;
    }
    std::fclose(f);
    if (!ok) {
        if (loaded) gfx->freeBitmap(loaded);
        return false;
    }

    bitmap = loaded;
    imgData.width = header.width;
    imgData.height = header.height;
    imgData.pitch = header.width * 4;
    imgData.scale = header.scale;
    logicalWidth = header.logicalWidth;
    logicalHeight = header.logicalHeight;
    logicalSizeKnown = header.logicalSizeKnown != 0;
    svgViewOffset = {header.viewX, header.viewY};
    isSVGImage = header.isSVG != 0;
    isOpaque = header.isOpaque != 0;
    smoothScaling = header.smooth != 0;

    reloadInfo.path = name;
    reloadInfo.zip = zip;
    reloadInfo.useZip = zip != nullptr || !fromProject;
    reloadInfo.fromProject = fromProject;
    reloadInfo.halfQuality = halfQuality;
    reloadInfo.valid = true;

    if (!isOpaque) {
        int width, height, rowBytes;
        gfx->getBitmapData(bitmap, &width, &height, &rowBytes, &mask, &data);
        alpha8.resize(static_cast<size_t>(width) * height);
        for (int y = 0; y < height; y++) {
            const uint8_t *maskRow = mask + static_cast<size_t>(y) * rowBytes;
            uint8_t *out = alpha8.data() + static_cast<size_t>(y) * width;
            for (int x = 0; x < width; x++)
                out[x] = (maskRow[x >> 3] & (0x80 >> (x & 7))) ? 255 : 0;
        }
    }
    return true;
}

void Image_Playdate::saveToCache(const std::string &name, float scale) {
    if (!cacheable || !bitmap) return;

    static bool directoryMade = false;
    if (!directoryMade) {
        FileSystem::createDirectory(OS::getScratchFolderLocation() + "cache/images/");
        directoryMade = true;
    }

    int width, height, rowBytes;
    uint8_t *mask, *data;
    se_pd->graphics->getBitmapData(bitmap, &width, &height, &rowBytes, &mask, &data);
    if (!data || !mask) return;

    CacheHeader header = {};
    header.magic = CacheMagic;
    header.width = width;
    header.height = height;
    header.rowBytes = rowBytes;
    header.scale = imgData.scale;
    header.logicalWidth = logicalWidth;
    header.logicalHeight = logicalHeight;
    header.viewX = svgViewOffset.first;
    header.viewY = svgViewOffset.second;
    header.logicalSizeKnown = logicalSizeKnown;
    header.isSVG = isSVGImage;
    header.isOpaque = isOpaque;
    header.smooth = smoothScaling;

    const std::string path = cachePath(name, cacheHalfQuality, scale);
    const std::string partial = path + ".tmp";
    FILE *f = std::fopen(partial.c_str(), "wb");
    if (!f) return;
    const size_t bytes = static_cast<size_t>(rowBytes) * height;
    const bool ok = std::fwrite(&header, sizeof(header), 1, f) == 1 && std::fwrite(data, 1, bytes, f) == bytes && std::fwrite(mask, 1, bytes, f) == bytes;
    std::fclose(f);
    if (ok) FileSystem::renameFile(partial, path);
    else FileSystem::removeFile(partial);
}

Image_Playdate::~Image_Playdate() {
    freeBitmaps();
}

void Image_Playdate::clearVariants() {
    for (Variant &variant : variants) {
        if (variant.bitmap) se_pd->graphics->freeBitmap(variant.bitmap);
        variant = Variant();
    }
    for (VariantKey &key : recentKeys)
        key = VariantKey();
}

Image_Playdate::Variant *Image_Playdate::variantFor(const VariantKey &key, LCDBitmap *source, float rotationDegrees, float xScale, float yScale) {
    for (Variant &variant : variants) {
        if (variant.used && variant.key == key) {
            variant.lastUsed = ++variantClock;
            return &variant;
        }
    }

    bool seen = false;
    for (const VariantKey &recent : recentKeys)
        if (recent == key) seen = true;
    if (!seen) {
        recentKeys[recentNext++ % RecentCount] = key;
        return nullptr;
    }
    if (key.width * key.height > 256 * 256) return nullptr;

    const auto *gfx = se_pd->graphics;
    int allocated = 0;
    LCDBitmap *made = gfx->rotatedBitmap(source, rotationDegrees, xScale, yScale, &allocated);
    if (!made) return nullptr;

    Variant *slot = nullptr;
    for (Variant &variant : variants)
        if (!variant.used) slot = &variant;
    if (!slot) {
        slot = &variants[0];
        for (Variant &variant : variants)
            if (variant.lastUsed < slot->lastUsed) slot = &variant;
        if (slot->bitmap) gfx->freeBitmap(slot->bitmap);
    }

    int width, height, rowBytes;
    uint8_t *mask, *data;
    gfx->getBitmapData(made, &width, &height, &rowBytes, &mask, &data);
    slot->used = true;
    slot->key = key;
    slot->bitmap = made;
    slot->width = width;
    slot->height = height;
    slot->lastUsed = ++variantClock;
    return slot;
}

void Image_Playdate::freeBitmaps() {
    clearVariants();
    if (bitmap) se_pd->graphics->freeBitmap(bitmap);
    if (flippedBitmap) se_pd->graphics->freeBitmap(flippedBitmap);
    if (shrunk) se_pd->graphics->freeBitmap(shrunk);
    if (shrunkFlipped) se_pd->graphics->freeBitmap(shrunkFlipped);
    bitmap = flippedBitmap = shrunk = shrunkFlipped = nullptr;
    shrunkWidth = shrunkHeight = 0;
}

nonstd::expected<void, std::string> Image_Playdate::setInitialTexture() {
    if (!imgData.pixels || imgData.width <= 0 || imgData.height <= 0) return nonstd::make_unexpected("No pixels to make a bitmap from");

    const auto *gfx = se_pd->graphics;
    bitmap = gfx->newBitmap(imgData.width, imgData.height, kColorClear);
    if (!bitmap) return nonstd::make_unexpected("Out of memory for a bitmap");

    int width, height, rowBytes;
    uint8_t *mask, *data;
    gfx->getBitmapData(bitmap, &width, &height, &rowBytes, &mask, &data);
    if (!data || !mask) return nonstd::make_unexpected("Bitmap has no pixel data");

    PlaydateGfx::Ditherer ditherer(dither, width);
    for (int y = 0; y < height; y++) {
        const uint8_t *src = static_cast<const uint8_t *>(imgData.pixels) + static_cast<size_t>(y) * imgData.pitch;
        uint8_t *dataRow = data + static_cast<size_t>(y) * rowBytes;
        uint8_t *maskRow = mask + static_cast<size_t>(y) * rowBytes;
        ditherer.startRow(y);

        for (int x = 0; x < width; x += 8) {
            uint8_t colorBits = 0, maskBits = 0;
            const int count = std::min(8, width - x);
            for (int i = 0; i < count; i++, src += 4) {
                const uint8_t bit = 0x80 >> i;
                if (src[3] < 128) continue;
                maskBits |= bit;
                if (ditherer.decide(x + i, PlaydateGfx::luminance(src[0], src[1], src[2]))) colorBits |= bit;
            }
            dataRow[x >> 3] = colorBits;
            maskRow[x >> 3] = maskBits;
        }
    }

    discardColorData();
    return {};
}

nonstd::expected<void, std::string> Image_Playdate::refreshTexture() {
    freeBitmaps();
    return setInitialTexture();
}

LCDBitmap *Image_Playdate::getFlipped() {
    if (!flippedBitmap) {
        const auto *gfx = se_pd->graphics;
        flippedBitmap = gfx->newBitmap(imgData.width, imgData.height, kColorClear);
        if (!flippedBitmap) return bitmap;
        gfx->pushContext(flippedBitmap);
        gfx->drawBitmap(bitmap, 0, 0, kBitmapFlippedX);
        gfx->popContext();
    }
    return flippedBitmap;
}

LCDBitmap *Image_Playdate::getShrunk(int width, int height) {
    if (shrunk && std::abs(shrunkWidth - width) <= std::max(1, width / 32) && std::abs(shrunkHeight - height) <= std::max(1, height / 32)) return shrunk;

    const auto *gfx = se_pd->graphics;
    int srcWidth, srcHeight, srcRowBytes;
    uint8_t *srcMask, *srcData;
    gfx->getBitmapData(bitmap, &srcWidth, &srcHeight, &srcRowBytes, &srcMask, &srcData);
    if (!srcData || !srcMask) return nullptr;

    LCDBitmap *out = gfx->newBitmap(width, height, kColorClear);
    if (!out) return nullptr;
    int outWidth, outHeight, outRowBytes;
    uint8_t *outMask, *outData;
    gfx->getBitmapData(out, &outWidth, &outHeight, &outRowBytes, &outMask, &outData);
    if (!outData || !outMask) {
        gfx->freeBitmap(out);
        return nullptr;
    }

    std::vector<uint16_t> column(srcWidth);
    std::vector<uint32_t> columnSize(width, 0), opaque(width), white(width);
    for (int x = 0; x < srcWidth; x++) {
        column[x] = static_cast<uint16_t>(static_cast<int64_t>(x) * width / srcWidth);
        columnSize[column[x]]++;
    }

    int rowsInGroup = 0, group = 0;
    PlaydateGfx::Ditherer ditherer(dither, width);
    const auto flush = [&] {
        if (rowsInGroup == 0) return;
        ditherer.startRow(group);
        uint8_t *dataRow = outData + static_cast<size_t>(group) * outRowBytes;
        uint8_t *maskRow = outMask + static_cast<size_t>(group) * outRowBytes;
        for (int x = 0; x < width; x++) {
            const uint32_t area = columnSize[x] * rowsInGroup;
            const uint8_t bit = 0x80 >> (x & 7);
            if (opaque[x] * 2 >= area && opaque[x] > 0) {
                maskRow[x >> 3] |= bit;
                if (ditherer.decide(x, static_cast<int>(white[x] * 255 / opaque[x]))) dataRow[x >> 3] |= bit;
            }
            opaque[x] = white[x] = 0;
        }
        rowsInGroup = 0;
    };

    for (int y = 0; y < srcHeight; y++) {
        const int targetGroup = static_cast<int>(static_cast<int64_t>(y) * height / srcHeight);
        if (targetGroup != group) {
            flush();
            group = targetGroup;
        }
        rowsInGroup++;
        const uint8_t *dataRow = srcData + static_cast<size_t>(y) * srcRowBytes;
        const uint8_t *maskRow = srcMask + static_cast<size_t>(y) * srcRowBytes;
        for (int x = 0; x < srcWidth; x++) {
            const uint8_t bit = 0x80 >> (x & 7);
            if (!(maskRow[x >> 3] & bit)) continue;
            opaque[column[x]]++;
            if (dataRow[x >> 3] & bit) white[column[x]]++;
        }
    }
    flush();

    clearVariants();
    if (shrunk) gfx->freeBitmap(shrunk);
    if (shrunkFlipped) {
        gfx->freeBitmap(shrunkFlipped);
        shrunkFlipped = nullptr;
    }
    shrunk = out;
    shrunkWidth = width;
    shrunkHeight = height;
    return shrunk;
}

LCDBitmap *Image_Playdate::getShrunkFlipped() {
    if (!shrunkFlipped) {
        const auto *gfx = se_pd->graphics;
        shrunkFlipped = gfx->newBitmap(shrunkWidth, shrunkHeight, kColorClear);
        if (!shrunkFlipped) return shrunk;
        gfx->pushContext(shrunkFlipped);
        gfx->drawBitmap(shrunk, 0, 0, kBitmapFlippedX);
        gfx->popContext();
    }
    return shrunkFlipped;
}

void Image_Playdate::render(ImageRenderParams &params) {
    if (!bitmap) return;
    freeTimer = maxFreeTimer;

    if (params.opacity < 0.5f) return;

    const float drawWidth = imgData.width / imgData.scale * params.scale * params.stretchX;
    const float drawHeight = imgData.height / imgData.scale * params.scale * params.stretchY;
    if (drawWidth < 0.5f || drawHeight < 0.5f) return;

    const bool rotated = std::abs(params.rotation) > 0.0005f;

    float left = params.centered ? params.x - drawWidth / 2.0f : params.x;
    float top = params.centered ? params.y - drawHeight / 2.0f : params.y;

    {
        const float centerX = left + drawWidth / 2.0f, centerY = top + drawHeight / 2.0f;
        const float reachX = rotated ? (drawWidth + drawHeight) * 0.5f : drawWidth * 0.5f;
        const float reachY = rotated ? (drawWidth + drawHeight) * 0.5f : drawHeight * 0.5f;
        if (centerX + reachX < 0.0f || centerX - reachX > Playdate::ScreenWidth || centerY + reachY < 0.0f || centerY - reachY > Playdate::ScreenHeight) return;
    }

    float xScale = drawWidth / imgData.width;
    float yScale = drawHeight / imgData.height;
    const auto *gfx = se_pd->graphics;

    LCDBitmap *base = bitmap;
    LCDBitmap *baseFlipped = nullptr;
    if (xScale < 0.9f && yScale < 0.9f) {
        const int wantedWidth = std::max(1, static_cast<int>(std::lround(drawWidth)));
        const int wantedHeight = std::max(1, static_cast<int>(std::lround(drawHeight)));
        if (LCDBitmap *small = getShrunk(wantedWidth, wantedHeight)) {
            base = small;
            xScale = drawWidth / shrunkWidth;
            yScale = drawHeight / shrunkHeight;
            if (std::abs(drawWidth - shrunkWidth) < 1.5f && std::abs(drawHeight - shrunkHeight) < 1.5f) {
                xScale = yScale = 1.0f;
                if (params.centered) {
                    left = params.x - shrunkWidth / 2.0f;
                    top = params.y - shrunkHeight / 2.0f;
                }
            }
            baseFlipped = params.flip ? getShrunkFlipped() : nullptr;
        }
    }

    if (base == bitmap && std::abs(drawWidth - imgData.width) < 1.0f && std::abs(drawHeight - imgData.height) < 1.0f) xScale = yScale = 1.0f;

    LCDBitmapDrawMode previousMode = kDrawModeCopy;
    if (params.brightness >= 100) previousMode = gfx->setDrawMode(kDrawModeFillWhite);
    else if (params.brightness <= -100) previousMode = gfx->setDrawMode(kDrawModeFillBlack);

    LCDBitmap *source = params.flip ? (baseFlipped ? baseFlipped : (base == bitmap ? getFlipped() : base)) : base;
    const int baseWidth = base == bitmap ? imgData.width : shrunkWidth;
    const int baseHeight = base == bitmap ? imgData.height : shrunkHeight;

    if (!rotated && xScale == 1.0f && yScale == 1.0f) {
        gfx->drawBitmap(source, static_cast<int>(std::lround(left)), static_cast<int>(std::lround(top)), kBitmapUnflipped);
    } else {
        const float centerX = xScale == 1.0f ? left + baseWidth / 2.0f : left + drawWidth / 2.0f;
        const float centerY = yScale == 1.0f ? top + baseHeight / 2.0f : top + drawHeight / 2.0f;
        const float degrees = std::round(params.rotation * 180.0f / 3.14159265358979f);

        VariantKey key;
        key.flip = params.flip;
        key.rotation = rotated ? static_cast<int>(degrees) : 0;
        key.width = static_cast<int>(std::lround(drawWidth));
        key.height = static_cast<int>(std::lround(drawHeight));
        key.baseWidth = base == bitmap ? 0 : shrunkWidth;

        if (const Variant *variant = variantFor(key, source, rotated ? degrees : 0.0f, xScale, yScale)) {
            gfx->drawBitmap(variant->bitmap, static_cast<int>(std::lround(centerX - variant->width / 2.0f)),
                            static_cast<int>(std::lround(centerY - variant->height / 2.0f)), kBitmapUnflipped);
        } else if (rotated) {
            gfx->drawRotatedBitmap(source, static_cast<int>(std::lround(centerX)), static_cast<int>(std::lround(centerY)),
                                   params.rotation * 180.0f / 3.14159265358979f, 0.5f, 0.5f, xScale, yScale);
        } else {
            gfx->drawScaledBitmap(source, static_cast<int>(std::lround(left)), static_cast<int>(std::lround(top)), xScale, yScale);
        }
    }

    if (params.brightness >= 100 || params.brightness <= -100) gfx->setDrawMode(previousMode);
}

void Image_Playdate::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    if (!bitmap || width <= 0 || height <= 0) return;
    freeTimer = maxFreeTimer;

    const double left = centered ? xPos - width / 2 : xPos;
    const double top = centered ? yPos - height / 2 : yPos;
    se_pd->graphics->drawScaledBitmap(bitmap, static_cast<int>(std::lround(left)), static_cast<int>(std::lround(top)),
                                      static_cast<float>(width / imgData.width), static_cast<float>(height / imgData.height));
}

void *Image_Playdate::getNativeTexture() {
    return bitmap;
}

size_t Image_Playdate::gpuBytes() const {
    const size_t rowBytes = (static_cast<size_t>(imgData.width) + 7) / 8;
    const size_t one = rowBytes * imgData.height * 2;
    const size_t small = ((static_cast<size_t>(shrunkWidth) + 7) / 8) * shrunkHeight * 2;
    size_t variantBytes = 0;
    for (const Variant &variant : variants)
        if (variant.used) variantBytes += ((static_cast<size_t>(variant.width) + 7) / 8) * variant.height * 2;
    return (bitmap ? one : 0) + (flippedBitmap ? one : 0) + (shrunk ? small : 0) + (shrunkFlipped ? small : 0) + variantBytes;
}
