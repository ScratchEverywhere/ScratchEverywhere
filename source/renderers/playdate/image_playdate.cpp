#include "image_playdate.hpp"
#include "gfx_playdate.hpp"
#include "nonstd/expected.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

Image_Playdate::Image_Playdate(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {640, 480};

    const auto initResult = init(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_Playdate::Image_Playdate(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {640, 480};

    const auto initResult = init(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_Playdate::~Image_Playdate() {
    freeBitmaps();
}

void Image_Playdate::freeBitmaps() {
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

    for (int y = 0; y < height; y++) {
        const uint8_t *src = static_cast<const uint8_t *>(imgData.pixels) + static_cast<size_t>(y) * imgData.pitch;
        uint8_t *dataRow = data + static_cast<size_t>(y) * rowBytes;
        uint8_t *maskRow = mask + static_cast<size_t>(y) * rowBytes;

        for (int x = 0; x < width; x += 8) {
            uint8_t colorBits = 0, maskBits = 0;
            const int count = std::min(8, width - x);
            for (int i = 0; i < count; i++, src += 4) {
                const uint8_t bit = 0x80 >> i;
                if (src[3] >= 128) maskBits |= bit;
                if (PlaydateGfx::luminance(src[0], src[1], src[2]) > PlaydateGfx::bayerThreshold(x + i, y)) colorBits |= bit;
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
    const auto flush = [&] {
        if (rowsInGroup == 0) return;
        uint8_t *dataRow = outData + static_cast<size_t>(group) * outRowBytes;
        uint8_t *maskRow = outMask + static_cast<size_t>(group) * outRowBytes;
        for (int x = 0; x < width; x++) {
            const uint32_t area = columnSize[x] * rowsInGroup;
            const uint8_t bit = 0x80 >> (x & 7);
            if (opaque[x] * 2 >= area && opaque[x] > 0) {
                maskRow[x >> 3] |= bit;
                if (white[x] * 255 / opaque[x] > PlaydateGfx::bayerThreshold(x, group)) dataRow[x >> 3] |= bit;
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

    float left = params.centered ? params.x - drawWidth / 2.0f : params.x;
    float top = params.centered ? params.y - drawHeight / 2.0f : params.y;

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
    const bool rotated = std::abs(params.rotation) > 0.0005f;
    if (rotated) {
        const float centerX = xScale == 1.0f ? left + (base == bitmap ? imgData.width : shrunkWidth) / 2.0f : left + drawWidth / 2.0f;
        const float centerY = yScale == 1.0f ? top + (base == bitmap ? imgData.height : shrunkHeight) / 2.0f : top + drawHeight / 2.0f;
        gfx->drawRotatedBitmap(source, static_cast<int>(std::lround(centerX)), static_cast<int>(std::lround(centerY)),
                               params.rotation * 180.0f / 3.14159265358979f, 0.5f, 0.5f, xScale, yScale);
    } else if (std::abs(xScale - 1.0f) < 0.002f && std::abs(yScale - 1.0f) < 0.002f) {
        gfx->drawBitmap(source, static_cast<int>(std::lround(left)), static_cast<int>(std::lround(top)), kBitmapUnflipped);
    } else {
        gfx->drawScaledBitmap(source, static_cast<int>(std::lround(left)), static_cast<int>(std::lround(top)), xScale, yScale);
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
    return (bitmap ? one : 0) + (flippedBitmap ? one : 0) + (shrunk ? small : 0) + (shrunkFlipped ? small : 0);
}
