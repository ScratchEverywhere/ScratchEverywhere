#include "image_playdate.hpp"
#include "gfx_playdate.hpp"
#include "nonstd/expected.hpp"
#include <algorithm>
#include <cmath>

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
    bitmap = flippedBitmap = nullptr;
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

void Image_Playdate::render(ImageRenderParams &params) {
    if (!bitmap) return;
    freeTimer = maxFreeTimer;

    if (params.opacity < 0.5f) return;

    const float drawWidth = imgData.width / imgData.scale * params.scale * params.stretchX;
    const float drawHeight = imgData.height / imgData.scale * params.scale * params.stretchY;
    if (drawWidth < 0.5f || drawHeight < 0.5f) return;

    const float left = params.centered ? params.x - drawWidth / 2.0f : params.x;
    const float top = params.centered ? params.y - drawHeight / 2.0f : params.y;

    const float xScale = drawWidth / imgData.width;
    const float yScale = drawHeight / imgData.height;
    const auto *gfx = se_pd->graphics;

    LCDBitmapDrawMode previousMode = kDrawModeCopy;
    if (params.brightness >= 100) previousMode = gfx->setDrawMode(kDrawModeFillWhite);
    else if (params.brightness <= -100) previousMode = gfx->setDrawMode(kDrawModeFillBlack);

    LCDBitmap *source = params.flip ? getFlipped() : bitmap;
    const bool rotated = std::abs(params.rotation) > 0.0005f;
    if (rotated) {
        gfx->drawRotatedBitmap(source, static_cast<int>(std::lround(left + drawWidth / 2.0f)), static_cast<int>(std::lround(top + drawHeight / 2.0f)),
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
    return (bitmap ? one : 0) + (flippedBitmap ? one : 0);
}
