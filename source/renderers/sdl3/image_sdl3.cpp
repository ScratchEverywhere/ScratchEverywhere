#include "image_sdl3.hpp"
#include "SDL3/SDL_pixels.h"
#include "batch_sdl3.hpp"
#include "nonstd/expected.hpp"
#include "renderer_sdl3.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <image.hpp>
#include <log.hpp>
#include <os.hpp>
#include <pixel_snap.hpp>
#include <string>
#include <unordered_map>
#include <unzip.hpp>
#include <vector>

void Image_SDL3::render(ImageRenderParams &params) {
    if (!texture || imgData.width <= 0 || imgData.height <= 0) return;

    const float opacity = std::clamp(params.opacity, 0.0f, 1.0f);
    if (opacity <= 0.0f) return;

    const float floatW = imgData.width / imgData.scale * params.scale * params.stretchX;
    const float floatH = imgData.height / imgData.scale * params.scale * params.stretchY;
    const float floatX = params.centered ? params.x - (floatW / 2.0f) : params.x;
    const float floatY = params.centered ? params.y - (floatH / 2.0f) : params.y;

    float snapLeft, snapTop, snapW, snapH;
    PixelSnap::span(floatX, floatW, snapLeft, snapW);
    PixelSnap::span(floatY, floatH, snapTop, snapH, true);

    const float left = std::round(snapLeft);
    const float top = std::round(snapTop);
    const float right = left + std::max(1.0f, std::round(snapLeft + snapW) - left);
    const float bottom = top + std::max(1.0f, std::round(snapTop + snapH) - top);

    const float texW = static_cast<float>(imgData.width);
    const float texH = static_cast<float>(imgData.height);
    float srcX = 0.0f, srcY = 0.0f, srcW = texW, srcH = texH;
    if (params.subrect) {
        srcX = static_cast<float>(params.subrect->x);
        srcY = static_cast<float>(params.subrect->y);
        srcW = static_cast<float>(params.subrect->w);
        srcH = static_cast<float>(params.subrect->h);
    }
    float u0 = srcX / texW, v0 = srcY / texH;
    float u1 = (srcX + srcW) / texW, v1 = (srcY + srcH) / texH;
    if (params.flip) std::swap(u0, u1);

    CropBounds crop = cropBounds();
    if (params.flip) crop = {1.0f - crop.right, crop.top, 1.0f - crop.left, crop.bottom};
    const float cropLeft = left + (right - left) * crop.left, cropRight = left + (right - left) * crop.right;
    const float cropTop = top + (bottom - top) * crop.top, cropBottom = top + (bottom - top) * crop.bottom;

    SDL_FPoint pos[4] = {{cropLeft, cropTop}, {cropRight, cropTop}, {cropRight, cropBottom}, {cropLeft, cropBottom}};
    if (params.rotation != 0.0f) {
        float c, s;
        if (params.hasRotationTrig) {
            c = params.rotCos;
            s = params.rotSin;
        } else {
            Math::sinCos(params.rotation, s, c);
        }
        const float cx = (left + right) * 0.5f;
        const float cy = (top + bottom) * 0.5f;
        for (SDL_FPoint &p : pos) {
            const float dx = p.x - cx, dy = p.y - cy;
            p.x = cx + dx * c - dy * s;
            p.y = cy + dx * s + dy * c;
        }
    }
    const SDL_FPoint uv[4] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};

    SDL_FColor color = {1.0f, 1.0f, 1.0f, opacity};
    if (params.brightness < 0) {
        const float k = std::clamp(1.0f + params.brightness * 0.01f, 0.0f, 1.0f);
        color.r = color.g = color.b = k;
    }

    const SDL_BlendMode blend = params.blend ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE;
    SDL3Batch::addQuad(texture, blend, pos, uv, color);

    if (params.brightness > 0) {
        const float addAlpha = std::clamp(params.brightness * 0.01f, 0.0f, 1.0f) * opacity;
        if (addAlpha > 0.0f) SDL3Batch::addQuad(texture, SDL_BLENDMODE_ADD, pos, uv, {1.0f, 1.0f, 1.0f, addAlpha});
    }

    freeTimer = maxFreeTimer;
}

// I doubt you want to mess with this...
void Image_SDL3::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    if (!texture || imgData.width <= 0 || imgData.height <= 0) return;

    const float destX = xPos - (centered ? width / 2.0f : 0);
    const float destY = yPos - (centered ? height / 2.0f : 0);
    const float srcPadding = std::max(1.0f, std::min(std::min(static_cast<float>(padding), getWidth() / 2.0f), static_cast<float>(getHeight())) / 2.0f);

    const float imgW = static_cast<float>(imgData.width);
    const float imgH = static_cast<float>(imgData.height);
    const float srcCenterWidth = std::max(0.0f, imgW - 2 * srcPadding);
    const float srcCenterHeight = std::max(0.0f, imgH - 2 * srcPadding);
    const float dstCenterWidth = std::max(0.0f, static_cast<float>(width) - 2 * srcPadding);
    const float dstCenterHeight = std::max(0.0f, static_cast<float>(height) - 2 * srcPadding);

    SDL3Batch::flushIfUsing(texture);
    SDL_ScaleMode originalScaleMode;
    SDL_GetTextureScaleMode(texture, &originalScaleMode);
    SDL_SetTextureScaleMode(texture, smoothScaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);

    const SDL_FColor white = {1.0f, 1.0f, 1.0f, 1.0f};
    auto slice = [&](float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh) {
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
        SDL3Batch::addRect(texture, SDL_BLENDMODE_BLEND, {dx, dy, dw, dh},
                           {sx / imgW, sy / imgH, sw / imgW, sh / imgH}, white);
    };

    const float p = srcPadding;
    const float midX = destX + p, rightX = destX + p + dstCenterWidth;
    const float midY = destY + p, bottomY = destY + p + dstCenterHeight;

    slice(0, 0, p, p, destX, destY, p, p);
    slice(p, 0, srcCenterWidth, p, midX, destY, dstCenterWidth, p);
    slice(imgW - p, 0, p, p, rightX, destY, p, p);
    slice(0, p, p, srcCenterHeight, destX, midY, p, dstCenterHeight);
    slice(p, p, srcCenterWidth, srcCenterHeight, midX, midY, dstCenterWidth, dstCenterHeight);
    slice(imgW - p, p, p, srcCenterHeight, rightX, midY, p, dstCenterHeight);
    slice(0, imgH - p, p, p, destX, bottomY, p, p);
    slice(p, imgH - p, srcCenterWidth, p, midX, bottomY, dstCenterWidth, p);
    slice(imgW - p, imgH - p, p, p, rightX, bottomY, p, p);

    SDL3Batch::flush();
    SDL_SetTextureScaleMode(texture, originalScaleMode);
    freeTimer = maxFreeTimer;
}

void *Image_SDL3::getNativeTexture() {
    return texture;
}

bool Image_SDL3::setSmooth(bool on) {
    smoothScaling = on;
    if (texture) {
        SDL3Batch::flushIfUsing(texture);
        SDL_SetTextureScaleMode(texture, on ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    }
    return true;
}

nonstd::expected<void, std::string> Image_SDL3::setInitialTexture() {
    SDL_PixelFormat format = imgData.format == ImageFormat::RGBA4 ? SDL_PIXELFORMAT_RGBA4444 : imgData.format == ImageFormat::RGB565 ? SDL_PIXELFORMAT_RGB565
                                                                                                                                     : SDL_PIXELFORMAT_RGBA32;

    texture = SDL_CreateTexture(sdlRenderer, format, SDL_TEXTUREACCESS_STATIC, imgData.storedWidth(), imgData.storedHeight());

    if (!texture) {
        const std::string err = "Failed to create texture: " + std::string(SDL_GetError());
        Log::logError(err);
        return nonstd::make_unexpected(err);
    }

    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture, smoothScaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);

    if (!SDL_UpdateTexture(texture, nullptr, imgData.pixels, imgData.pitch)) {
        const std::string err = "Failed to update texture: " + std::string(SDL_GetError());
        Log::logError(err);
        return nonstd::make_unexpected(err);
    }

    discardColorData();

    return {};
}

nonstd::expected<void, std::string> Image_SDL3::refreshTexture() {
    if (texture) {
        SDL3Batch::textureDestroyed(texture);
        SDL_DestroyTexture(texture);
        texture = nullptr;
    }
    return setInitialTexture();
}

Image_SDL3::Image_SDL3(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    sdlRenderer = static_cast<Renderer_SDL3 *>(Render::getGlobalRenderer())->Sdlrenderer;

    const unsigned int maxTextureSizeSquare = SDL_GetNumberProperty(SDL_GetRendererProperties(sdlRenderer), SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0);
    maxTextureSize = {maxTextureSizeSquare, maxTextureSizeSquare};
    cropAlignment = 8;

    const auto initResult = initCached(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_SDL3::Image_SDL3(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    sdlRenderer = static_cast<Renderer_SDL3 *>(Render::getGlobalRenderer())->Sdlrenderer;

    const unsigned int maxTextureSizeSquare = SDL_GetNumberProperty(SDL_GetRendererProperties(sdlRenderer), SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0);
    maxTextureSize = {maxTextureSizeSquare, maxTextureSizeSquare};
    cropAlignment = 8;

    const auto initResult = initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    const auto potentialError = setInitialTexture();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_SDL3::~Image_SDL3() {
    if (texture) {
        SDL3Batch::textureDestroyed(texture);
        SDL_DestroyTexture(texture);
    }
}