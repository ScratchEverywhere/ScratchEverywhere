#include "image_c2d.hpp"
#include "nonstd/expected.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <log.hpp>
#include <math.hpp>
#include <os.hpp>
#include <pixel_snap.hpp>
#include <string>
#include <unzip.hpp>
#include <vector>

const uint32_t Image_C2D::rgbaToAgbr(uint32_t px) {
    uint8_t r = (px & 0xff000000) >> 24;
    uint8_t g = (px & 0x00ff0000) >> 16;
    uint8_t b = (px & 0x0000ff00) >> 8;
    uint8_t a = px & 0x000000ff;
    return (a << 24) | (b << 16) | (g << 8) | r;
}

void Image_C2D::render(ImageRenderParams &params) {

    float x = params.x;
    float y = params.y;
    float scaleX = params.scale * params.stretchX;
    const float scaleY = params.scale * params.stretchY;
    const int &brightness = params.brightness;
    const double rotation = params.rotation;
    const float &opacity = params.opacity;
    const bool &centered = params.centered;
    bool &flip = params.flip;

    const int drawW = params.subrect ? params.subrect->w : getWidth();
    const int drawH = params.subrect ? params.subrect->h : getHeight();

    if (!centered) {
        x += drawW / 2;
        y += drawH / 2;
    }

    if (flip) {
        x -= drawW * std::abs(scaleX);
        scaleX = -std::abs(scaleX);
    }

    Tex3DS_SubTexture subtex;

    if (params.subrect != nullptr) {
        const float texWidth = static_cast<float>(texture.tex->width);
        const float texHeight = static_cast<float>(texture.tex->height);

        const float x = static_cast<float>(params.subrect->x);
        const float y = static_cast<float>(params.subrect->y);
        const float w = static_cast<float>(params.subrect->w);
        const float h = static_cast<float>(params.subrect->h);

        float top = (texHeight - (y + h)) / texHeight;
        float bottom = (texHeight - y) / texHeight;
        if (top < bottom) std::swap(top, bottom);

        subtex = {
            .width = static_cast<uint16_t>(w),
            .height = static_cast<uint16_t>(h),
            .left = x / texWidth,
            .top = top,
            .right = (x + w) / texWidth,
            .bottom = bottom};
    } else {
        subtex = *texture.subtex;
    }

    C2D_ImageTint tinty;

    if (brightness != 0.0f || opacity != 1.0f) {
        float brightnessEffect = brightness * 0.01f;
        float alpha = 255.0f * (opacity);
        if (brightnessEffect > 0)
            C2D_PlainImageTint(&tinty, C2D_Color32(255, 255, 255, alpha), brightnessEffect);
        else
            C2D_PlainImageTint(&tinty, C2D_Color32(0, 0, 0, alpha), brightnessEffect);
    } else C2D_AlphaImageTint(&tinty, 1.0f);

    float finalScaleX = scaleX / imgData.scale;
    float finalScaleY = scaleY / imgData.scale;

    if (PixelSnap::unrotated(rotation) && drawW > 0 && drawH > 0) {
        const float w = drawW * std::abs(finalScaleX);
        const float h = drawH * std::abs(finalScaleY);
        float left, top, snappedW, snappedH;
        PixelSnap::span(x - w / 2.0f, w, left, snappedW);
        PixelSnap::span(y - h / 2.0f, h, top, snappedH, true);
        x = left + snappedW / 2.0f;
        y = top + snappedH / 2.0f;
        finalScaleX = (finalScaleX < 0 ? -snappedW : snappedW) / drawW;
        finalScaleY = (finalScaleY < 0 ? -snappedH : snappedH) / drawH;
    }

    if (imgData.isCropped()) {
        const ImageSubrect &crop = imgData.crop;
        const float offsetX = (crop.x + (crop.w - imgData.width) / 2.0f) * finalScaleX;
        const float offsetY = (crop.y + (crop.h - imgData.height) / 2.0f) * finalScaleY;
        const float c = std::cos(params.rotation), s = std::sin(params.rotation);
        x += offsetX * c - offsetY * s;
        y += offsetX * s + offsetY * c;
    }

    C2D_DrawImageAtRotated({texture.tex, &subtex}, x, y, 1, rotation, &tinty, finalScaleX, finalScaleY);
    freeTimer = maxFreeTimer;
}

void Image_C2D::renderSubrect(C2D_Image img, uint16_t srcX, uint16_t srcY, uint16_t srcW, uint16_t srcH, float destX, float destY, float destW, float destH, C2D_ImageTint *tint) {
    const uint16_t texW = img.tex->width;
    const uint16_t texH = img.tex->height;

    const Tex3DS_SubTexture subtex = {
        srcW,
        srcH,
        static_cast<float>(srcX) / texW,
        1 - static_cast<float>(srcY) / texH,
        static_cast<float>(srcX + srcW) / texW,
        1 - static_cast<float>(srcY + srcH) / texH};

    C2D_DrawImageAt({img.tex, &subtex}, destX, destY, 1, tint, 1.0f / srcW * destW, 1.0f / srcH * destH);
}

void Image_C2D::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {

    int renderPositionX = xPos;
    int renderPositionY = yPos;

    if (centered) {
        renderPositionX -= width / 2;
        renderPositionY -= height / 2;
    }

    // To anyone who needs to edit this, I hope you have an ultra-wide monitor
    renderSubrect(texture, 0, 0, padding, padding, renderPositionX, renderPositionY, padding, padding, nullptr);                                                                                                               // Top Left
    renderSubrect(texture, padding, 0, this->imgData.width - padding * 2, padding, renderPositionX + padding, renderPositionY, width - padding * 2, padding, nullptr);                                                         // Top
    renderSubrect(texture, this->imgData.width - padding, 0, padding, padding, renderPositionX + width - padding, renderPositionY, padding, padding, nullptr);                                                                 // Top Right
    renderSubrect(texture, 0, padding, padding, this->imgData.height - padding * 2, renderPositionX, renderPositionY + padding, padding, height - padding * 2, nullptr);                                                       // Left
    renderSubrect(texture, padding, padding, this->imgData.width - padding * 2, this->imgData.height - padding * 2, renderPositionX + padding, renderPositionY + padding, width - padding * 2, height - padding * 2, nullptr); // Center
    renderSubrect(texture, this->imgData.width - padding, padding, padding, this->imgData.height - padding * 2, renderPositionX + width - padding, renderPositionY + padding, padding, height - padding * 2, nullptr);         // Right
    renderSubrect(texture, 0, this->imgData.height - padding, padding, padding, renderPositionX, renderPositionY + height - padding, padding, padding, nullptr);                                                               // Bottom Left
    renderSubrect(texture, padding, this->imgData.height - padding, this->imgData.width - padding * 2, padding, renderPositionX + padding, renderPositionY + height - padding, width - padding * 2, padding, nullptr);         // Bottom
    renderSubrect(texture, this->imgData.width - padding, this->imgData.height - padding, padding, padding, renderPositionX + width - padding, renderPositionY + height - padding, padding, padding, nullptr);                 // Bottom Right
    freeTimer = maxFreeTimer;
}

namespace {
bool s_frameActive = false;
size_t s_vramReserve = Image_C2D::vramPenWorstCase + Image_C2D::vramMargin;

constexpr size_t minVramTextureBytes = 64 * 64 * 4;
constexpr size_t vramStagingBytes = 128 * 1024;

bool vramHasRoomFor(size_t bytes) {
    if (s_frameActive || bytes < minVramTextureBytes) return false;
    const size_t freeBytes = vramSpaceFree();
    return freeBytes > bytes && freeBytes - bytes >= s_vramReserve;
}
} // namespace

void Image_C2D::setVramReserve(size_t bytes) {
    s_vramReserve = bytes;
}

void Image_C2D::setFrameActive(bool active) {
    s_frameActive = active;
}

void Image_C2D::swizzleTileRows(uint32_t *dst, uint32_t texW, uint32_t texH, uint32_t firstTileRow, uint32_t tileRows) {
    const uint32_t srcW = std::min<uint32_t>(imgData.storedWidth(), texW);
    const uint32_t srcH = std::min<uint32_t>(imgData.storedHeight(), texH);
    const uint32_t tilesPerRow = texW >> 3;

    if (imgData.format == ImageFormat::RGBA4 || imgData.format == ImageFormat::RGB565) {
        const uint8_t *srcBytes = static_cast<const uint8_t *>(imgData.pixels);
        const size_t srcPitch = imgData.pitch > 0 ? static_cast<size_t>(imgData.pitch) : static_cast<size_t>(imgData.storedWidth()) * 2;
        uint16_t *dst16 = reinterpret_cast<uint16_t *>(dst);

        for (uint32_t tileRow = 0; tileRow < tileRows; tileRow++) {
            for (uint32_t ty = 0; ty < 8; ty++) {
                const uint32_t j = ((firstTileRow + tileRow) << 3) | ty;
                const bool rowHasPixels = j < srcH;
                const uint16_t *srcRow = rowHasPixels
                                             ? reinterpret_cast<const uint16_t *>(srcBytes + static_cast<size_t>(j) * srcPitch)
                                             : nullptr;

                for (uint32_t i = 0; i < texW; i++) {
                    const uint16_t texel = (rowHasPixels && i < srcW) ? srcRow[i] : 0;

                    // Swizzle magic to convert into a t3x format
                    const uint32_t offset = (((tileRow * tilesPerRow + (i >> 3)) << 6) +
                                             ((i & 1) | ((j & 1) << 1) | ((i & 2) << 1) |
                                              ((j & 2) << 2) | ((i & 4) << 2) | ((j & 4) << 3)));
                    dst16[offset] = texel;
                }
            }
        }
        return;
    }

    const uint32_t *src = reinterpret_cast<const uint32_t *>(imgData.pixels);
    for (uint32_t tileRow = 0; tileRow < tileRows; tileRow++) {
        for (uint32_t ty = 0; ty < 8; ty++) {
            const uint32_t j = ((firstTileRow + tileRow) << 3) | ty;
            const bool rowHasPixels = j < srcH;
            for (uint32_t i = 0; i < texW; i++) {
                const uint32_t abgr = (rowHasPixels && i < srcW) ? rgbaToAgbr(src[j * imgData.storedWidth() + i]) : 0;

                // Swizzle magic to convert into a t3x format
                const uint32_t offset = (((tileRow * tilesPerRow + (i >> 3)) << 6) +
                                         ((i & 1) | ((j & 1) << 1) | ((i & 2) << 1) |
                                          ((j & 2) << 2) | ((i & 4) << 2) | ((j & 4) << 3)));
                dst[offset] = abgr;
            }
        }
    }
}

void Image_C2D::fillTileRows(void *dst, const C3D_Tex *tex, size_t bpp, uint32_t firstTileRow, uint32_t tileRows) {
    if (cachedNative) {
        const size_t rowBytes = static_cast<size_t>(tex->width >> 3) * 64 * bpp;
        std::memcpy(dst, static_cast<const uint8_t *>(imgData.pixels) + rowBytes * firstTileRow, rowBytes * tileRows);
    } else {
        swizzleTileRows(static_cast<uint32_t *>(dst), tex->width, tex->height, firstTileRow, tileRows);
    }
}

bool Image_C2D::uploadToVram(C3D_Tex *tex, CacheWriter &cache) {
    const size_t bpp = (tex->fmt == GPU_RGBA8) ? 4 : 2;
    const uint32_t totalTileRows = tex->height >> 3;
    const size_t rowBytes = static_cast<size_t>(tex->width >> 3) * 64 * bpp;
    const uint32_t rowsPerChunk = std::clamp<uint32_t>(static_cast<uint32_t>(vramStagingBytes / rowBytes), 1, totalTileRows);

    uint32_t *staging = static_cast<uint32_t *>(linearAlloc(rowBytes * rowsPerChunk));
    if (!staging) return false;

    for (uint32_t row = 0; row < totalTileRows; row += rowsPerChunk) {
        const uint32_t rows = std::min(rowsPerChunk, totalTileRows - row);
        const size_t bytes = rowBytes * rows;
        fillTileRows(staging, tex, bpp, row, rows);
        cache.write(staging, bytes);
        GSPGPU_FlushDataCache(staging, bytes);
        C3D_SyncTextureCopy(staging, 0, reinterpret_cast<u32 *>(static_cast<u8 *>(tex->data) + rowBytes * row), 0, bytes, 8);
    }

    linearFree(staging);
    return true;
}

nonstd::expected<void, std::string> Image_C2D::setInitialTexture() {
    const int texWidth = imgData.storedWidth();
    const int texHeight = imgData.storedHeight();

    GPU_TEXCOLOR gpuFormat = GPU_RGBA8;
    size_t bpp = 4;
    if (imgData.format == ImageFormat::RGBA4) {
        gpuFormat = GPU_RGBA4;
        bpp = 2;
    } else if (imgData.format == ImageFormat::RGB565) {
        gpuFormat = GPU_RGB565;
        bpp = 2;
    }

    // Texture dimensions must be powers of two between 8 and 1024
    const uint32_t potWidth = std::clamp(Math::next_pow2(texWidth), static_cast<uint32_t>(8), static_cast<uint32_t>(1024));
    const uint32_t potHeight = std::clamp(Math::next_pow2(texHeight), static_cast<uint32_t>(8), static_cast<uint32_t>(1024));
    const size_t textureSize = static_cast<size_t>(potWidth) * potHeight * bpp;

    if (cachedNative && cachePayloadBytes != textureSize) {
        if (!dropCachedTexture()) return nonstd::make_unexpected("Bad cached texture, and the image failed to decode");
        return setInitialTexture();
    }

    C3D_Tex *tex = new C3D_Tex();
    tex->width = potWidth;
    tex->height = potHeight;

    // Subtexture
    Tex3DS_SubTexture *subtex = new Tex3DS_SubTexture();

    subtex->width = texWidth;
    subtex->height = texHeight;

    subtex->left = 0.0f;
    subtex->top = 1.0f;
    subtex->right = (float)texWidth / (float)tex->width;
    subtex->bottom = 1.0 - ((float)texHeight / (float)tex->height);

    CacheWriter cache(*this, tex->width, tex->height, textureSize);
    inVram = false;

    if (vramHasRoomFor(textureSize)) {
        if (!C3D_TexInitVRAM(tex, tex->width, tex->height, gpuFormat)) {
            Log::logWarning("[C2D] VRAM allocation failed for a " + std::to_string(tex->width) + "x" + std::to_string(tex->height) + " texture, using linear memory.");
        } else if (uploadToVram(tex, cache)) {
            inVram = true;
        } else {
            C3D_TexDelete(tex);
            Log::logWarning("[C2D] VRAM upload failed, using linear memory.");
        }
    }

    if (!inVram) {
        if (!C3D_TexInit(tex, tex->width, tex->height, gpuFormat)) {
            delete tex;
            delete subtex;
            return nonstd::make_unexpected("Texture initializing failed!");
        }
        if (!tex->data) {
            C3D_TexDelete(tex);
            delete tex;
            delete subtex;
            return nonstd::make_unexpected("Texture data is null!");
        }
        fillTileRows(tex->data, tex, bpp, 0, tex->height >> 3);
        C3D_TexFlush(tex);
        cache.write(tex->data, textureSize);
    }
    cache.finish();

    C3D_TexSetFilter(tex, smoothScaling ? GPU_LINEAR : GPU_NEAREST, GPU_LINEAR);

    texture.tex = tex;
    texture.subtex = subtex;
    free(imgData.pixels);
    imgData.pixels = nullptr;
    cachedNative = false;
    return {};
}

static inline uint32_t unswizzleTileOffset(int texWidth, int x, int y) {
    const int tileX = x >> 3;
    const int tileY = y >> 3;
    const int tilesPerRow = texWidth >> 3;
    const int tileBase = (tileY * tilesPerRow + tileX) << 6; // * 64 pixels

    const int inX = x & 7;
    const int inY = y & 7;
    const int pixelIndex =
        (inX & 1) |
        ((inY & 1) << 1) |
        ((inX & 2) << 1) |
        ((inY & 2) << 2) |
        ((inX & 4) << 2) |
        ((inY & 4) << 3);

    return static_cast<uint32_t>(tileBase + pixelIndex);
}

// this function may be expensive since the data needs to be un-Swizzle Magic'ed.
ImageData Image_C2D::getPixels(ImageSubrect rect) {
    ImageData out{};

    if (!texture.tex || !texture.tex->data) {
        out.format = ImageFormat::None;
        return out;
    }

    if (rect.x < 0) rect.x = 0;
    if (rect.y < 0) rect.y = 0;
    if (rect.x + rect.w > imgData.width) rect.w = imgData.width - rect.x;
    if (rect.y + rect.h > imgData.height) rect.h = imgData.height - rect.y;

    if (rect.w <= 0 || rect.h <= 0) {
        out.format = ImageFormat::None;
        return out;
    }

    const int bytesPerPixel = 4;
    const int dstPitch = rect.w * bytesPerPixel;

    uint32_t *dstPixels = (uint32_t *)calloc(static_cast<size_t>(rect.w) * rect.h, sizeof(uint32_t));
    if (!dstPixels) {
        Log::logError("[C2D] Failed to allocate " + std::to_string(rect.w * rect.h * 4) + " bytes in getPixels");
        out.format = ImageFormat::None;
        return out;
    }

    const int texWidth = texture.tex->width;
    const ImageSubrect &crop = imgData.crop;
    const int firstX = std::max(0, crop.x - rect.x), lastX = std::min(rect.w, crop.x + imgData.storedWidth() - rect.x);
    const int firstY = std::max(0, crop.y - rect.y), lastY = std::min(rect.h, crop.y + imgData.storedHeight() - rect.y);
    const int storedX = rect.x - crop.x, storedY = rect.y - crop.y;

    if (texture.tex->fmt == GPU_RGBA4) {
        const uint16_t *src = static_cast<const uint16_t *>(texture.tex->data);
        uint8_t *dstBytes = reinterpret_cast<uint8_t *>(dstPixels);
        for (int y = firstY; y < lastY; ++y) {
            uint8_t *dstRow = dstBytes + static_cast<size_t>(y) * dstPitch;
            for (int x = firstX; x < lastX; ++x) {
                const uint16_t px = src[unswizzleTileOffset(texWidth, storedX + x, storedY + y)];
                dstRow[x * 4 + 0] = static_cast<uint8_t>(((px >> 12) & 0xF) * 17);
                dstRow[x * 4 + 1] = static_cast<uint8_t>(((px >> 8) & 0xF) * 17);
                dstRow[x * 4 + 2] = static_cast<uint8_t>(((px >> 4) & 0xF) * 17);
                dstRow[x * 4 + 3] = static_cast<uint8_t>((px & 0xF) * 17);
            }
        }
    } else if (texture.tex->fmt == GPU_RGB565) {
        const uint16_t *src = static_cast<const uint16_t *>(texture.tex->data);
        uint8_t *dstBytes = reinterpret_cast<uint8_t *>(dstPixels);
        for (int y = firstY; y < lastY; ++y) {
            uint8_t *dstRow = dstBytes + static_cast<size_t>(y) * dstPitch;
            for (int x = firstX; x < lastX; ++x) {
                const uint16_t px = src[unswizzleTileOffset(texWidth, storedX + x, storedY + y)];
                const uint8_t r5 = (px >> 11) & 0x1F;
                const uint8_t g6 = (px >> 5) & 0x3F;
                const uint8_t b5 = px & 0x1F;
                dstRow[x * 4 + 0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
                dstRow[x * 4 + 1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
                dstRow[x * 4 + 2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
                dstRow[x * 4 + 3] = 255;
            }
        }
    } else {
        const uint32_t *src = static_cast<const uint32_t *>(texture.tex->data);
        for (int y = firstY; y < lastY; ++y) {
            for (int x = firstX; x < lastX; ++x) {
                const uint32_t abgr = src[unswizzleTileOffset(texWidth, storedX + x, storedY + y)];
                dstPixels[y * rect.w + x] = rgbaToAgbr(abgr);
            }
        }
    }

    out.width = rect.w;
    out.height = rect.h;
    out.format = ImageFormat::RGBA8;
    out.pitch = dstPitch;
    out.pixels = (unsigned char *)dstPixels;

    return out;
}

void *Image_C2D::getNativeTexture() {
    return &texture;
}

bool Image_C2D::setSmooth(bool on) {
    smoothScaling = on;
    if (texture.tex) C3D_TexSetFilter(texture.tex, on ? GPU_LINEAR : GPU_NEAREST, GPU_LINEAR);
    return true;
}

nonstd::expected<void, std::string> Image_C2D::refreshTexture() {
    if (texture.tex) {
        C3D_TexDelete(texture.tex);
        delete texture.tex;
        texture.tex = nullptr;
        inVram = false;
    }
    if (texture.subtex) {
        delete texture.subtex;
    }
    return setInitialTexture();
}

Image_C2D::Image_C2D(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {1024, 1024};
    cropAlignment = 8;
    nativeCache = true;

    const auto initResult = initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);

    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_C2D::Image_C2D(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {1024, 1024};
    cropAlignment = 8;
    nativeCache = true;
    const auto initResult = initCached(filePath, zip, bitmapHalfQuality, scale);

    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_C2D::~Image_C2D() {
    if (texture.tex) {
        imgData.pixels = nullptr;
        C3D_TexDelete(texture.tex);
        delete texture.tex;
        texture.tex = nullptr;
    }
    if (texture.subtex) {
        delete texture.subtex;
    }
}
