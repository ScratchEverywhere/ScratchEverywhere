#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include "image_metal.hpp"
#include "renderer_metal.hpp"
#include <algorithm>
#include <cmath>
#include <pixel_snap.hpp>
#include <vector>

static constexpr unsigned int maxMetalTextureSize = 16384;

static Renderer_Metal *metalRenderer() {
    if (Render::currentRenderer != Renderers::Metal) return nullptr;
    return static_cast<Renderer_Metal *>(Render::getGlobalRenderer());
}

Image_Metal::Image_Metal(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {maxMetalTextureSize, maxMetalTextureSize};
    cropAlignment = 64;

    const auto result = initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!result.has_value()) {
        error = result.error();
        return;
    }
    if (!setInitialTexture()) error = "Failed to create Metal texture.";
}

Image_Metal::Image_Metal(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {maxMetalTextureSize, maxMetalTextureSize};
    cropAlignment = 64;

    const auto result = initCached(filePath, zip, bitmapHalfQuality, scale);
    if (!result.has_value()) {
        error = result.error();
        return;
    }
    if (!setInitialTexture()) error = "Failed to create Metal texture.";
}

size_t Image_Metal::gpuBytes() const {
    return texture ? static_cast<size_t>(texture->allocatedSize()) : 0;
}

Image_Metal::~Image_Metal() {
    if (texture) {
        texture->release();
        texture = nullptr;
    }
}

bool Image_Metal::setInitialTexture() {
    if (imgData.width <= 0 || imgData.height <= 0) return true;

    Renderer_Metal *renderer = metalRenderer();
    if (!renderer || !renderer->getDevice()) return false;

    NS::AutoreleasePool *pool = NS::AutoreleasePool::alloc()->init();

    const bool mipmapped = isSVGImage && imgData.pixels && imgData.format == ImageFormat::RGBA8;
    premultiplied = imgData.pixels && imgData.format == ImageFormat::RGBA8 && !isOpaque;

    MTL::TextureDescriptor *descriptor = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRGBA8Unorm, imgData.storedWidth(), imgData.storedHeight(), mipmapped);
    descriptor->setUsage(MTL::TextureUsageShaderRead);
    texture = renderer->getDevice()->newTexture(descriptor);

    if (texture && imgData.pixels) {
        if (!premultiplied && !mipmapped) {
            texture->replaceRegion(MTL::Region::Make2D(0, 0, imgData.storedWidth(), imgData.storedHeight()), 0, imgData.pixels, imgData.pitch);
        } else {
            size_t w = static_cast<size_t>(imgData.storedWidth()), h = static_cast<size_t>(imgData.storedHeight());
            const uint8_t *src = static_cast<const uint8_t *>(imgData.pixels);
            const size_t srcPitch = imgData.pitch > 0 ? static_cast<size_t>(imgData.pitch) : w * 4;
            std::vector<uint8_t> level(w * h * 4);
            for (size_t y = 0; y < h; ++y) {
                for (size_t x = 0; x < w; ++x) {
                    const uint8_t *s = src + y * srcPitch + x * 4;
                    uint8_t *d = &level[(y * w + x) * 4];
                    const uint32_t a = s[3];
                    if (premultiplied) {
                        d[0] = static_cast<uint8_t>((s[0] * a + 127) / 255);
                        d[1] = static_cast<uint8_t>((s[1] * a + 127) / 255);
                        d[2] = static_cast<uint8_t>((s[2] * a + 127) / 255);
                    } else {
                        d[0] = s[0];
                        d[1] = s[1];
                        d[2] = s[2];
                    }
                    d[3] = static_cast<uint8_t>(a);
                }
            }
            texture->replaceRegion(MTL::Region::Make2D(0, 0, w, h), 0, level.data(), w * 4);
            const NS::UInteger levels = texture->mipmapLevelCount();
            for (NS::UInteger lvl = 1; lvl < levels; ++lvl) {
                const size_t nw = std::max<size_t>(1, w / 2), nh = std::max<size_t>(1, h / 2);
                std::vector<uint8_t> next(nw * nh * 4);
                for (size_t y = 0; y < nh; ++y) {
                    for (size_t x = 0; x < nw; ++x) {
                        const size_t x0 = std::min(w - 1, x * 2), x1 = std::min(w - 1, x * 2 + 1);
                        const size_t y0 = std::min(h - 1, y * 2), y1 = std::min(h - 1, y * 2 + 1);
                        for (int c = 0; c < 4; ++c) {
                            const uint32_t sum = level[(y0 * w + x0) * 4 + c] + level[(y0 * w + x1) * 4 + c] +
                                                 level[(y1 * w + x0) * 4 + c] + level[(y1 * w + x1) * 4 + c];
                            next[(y * nw + x) * 4 + c] = static_cast<uint8_t>((sum + 2) / 4);
                        }
                    }
                }
                w = nw;
                h = nh;
                level.swap(next);
                texture->replaceRegion(MTL::Region::Make2D(0, 0, w, h), lvl, level.data(), w * 4);
            }
        }
    }

    pool->release();

    if (!texture) return false;
    discardColorData();
    return true;
}

nonstd::expected<void, std::string> Image_Metal::refreshTexture() {
    if (texture) {
        texture->release();
        texture = nullptr;
    }
    if (!setInitialTexture()) return nonstd::make_unexpected("Failed to create Metal texture.");
    return {};
}

bool Image_Metal::setSmooth(bool on) {
    smoothScaling = on;
    return true;
}

void *Image_Metal::getNativeTexture() {
    return texture;
}

void Image_Metal::render(ImageRenderParams &params) {
    freeTimer = maxFreeTimer;

    Renderer_Metal *renderer = metalRenderer();
    if (!renderer || !texture) return;

    float x = params.x;
    float y = params.y;
    const bool centered = params.centered;
    const float rotation = params.rotation;

    const float scaleX = (params.flip ? -std::abs(params.scale) : std::abs(params.scale)) * params.stretchX;
    const float scaleY = params.scale * params.stretchY;

    float renderWidth, renderHeight;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;

    if (params.subrect) {
        renderWidth = params.subrect->w;
        renderHeight = params.subrect->h;
        const float tw = static_cast<float>(imgData.width);
        const float th = static_cast<float>(imgData.height);
        u0 = params.subrect->x / tw;
        v0 = params.subrect->y / th;
        u1 = (params.subrect->x + params.subrect->w) / tw;
        v1 = (params.subrect->y + params.subrect->h) / th;
    } else {
        renderWidth = getExactWidth();
        renderHeight = getExactHeight();
    }

    const float pivotX = centered ? 0.5f : 0.0f;
    const float pivotY = centered ? 0.5f : 0.0f;

    float drawW = renderWidth * scaleX;
    float drawH = renderHeight * scaleY;

    if (PixelSnap::unrotated(rotation) && renderWidth > 0 && renderHeight > 0) {
        const float absW = std::abs(drawW);
        const float absH = std::abs(drawH);
        const float leftEdge = centered ? x - absW / 2.0f : (drawW < 0 ? x - absW : x);
        const float topEdge = centered ? y - absH / 2.0f : (drawH < 0 ? y - absH : y);
        float left, top, snappedW, snappedH;
        PixelSnap::span(leftEdge, absW, left, snappedW);
        PixelSnap::span(topEdge, absH, top, snappedH, true);
        x = centered ? left + snappedW / 2.0f : (drawW < 0 ? left + snappedW : left);
        y = centered ? top + snappedH / 2.0f : (drawH < 0 ? top + snappedH : top);
        drawW = drawW < 0 ? -snappedW : snappedW;
        drawH = drawH < 0 ? -snappedH : snappedH;
    }

    const float c = std::cos(rotation);
    const float s = std::sin(rotation);
    auto corner = [&](float px, float py, float u, float v) -> TexturedVertex {
        const float dx = px - pivotX;
        const float dy = py - pivotY;
        return {x + c * drawW * dx - s * drawH * dy,
                y + s * drawW * dx + c * drawH * dy,
                u, v};
    };
    const TexturedVertex quad[4] = {
        corner(0.0f, 0.0f, u0, v0),
        corner(1.0f, 0.0f, u1, v0),
        corner(1.0f, 1.0f, u1, v1),
        corner(0.0f, 1.0f, u0, v1)};

    SpriteParams shaderParams;
    shaderParams.opacity = params.opacity;
    shaderParams.brightness = static_cast<float>(params.brightness);
    shaderParams.color = params.colorEffect;
    shaderParams.fisheye = params.fisheyeEffect;
    shaderParams.whirl = params.whirlEffect;
    shaderParams.pixelate = params.pixelateEffect;
    shaderParams.mosaic = params.mosaicEffect;
    shaderParams.premult = premultiplied ? 1.0f : 0.0f;
    shaderParams.texWidth = static_cast<float>(getWidth());
    shaderParams.texHeight = static_cast<float>(getHeight());
    const CropBounds crop = cropBounds();
    shaderParams.cropLeft = crop.left;
    shaderParams.cropTop = crop.top;
    shaderParams.cropRight = crop.right;
    shaderParams.cropBottom = crop.bottom;

    renderer->drawTexturedQuad(texture, smoothScaling, params.blend ? SpriteBlend::Alpha : SpriteBlend::Opaque, quad, shaderParams);
}

void Image_Metal::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    freeTimer = maxFreeTimer;

    Renderer_Metal *renderer = metalRenderer();
    if (!renderer || !texture) return;

    float destX = static_cast<float>(xPos);
    float destY = static_cast<float>(yPos);
    if (centered) {
        destX -= static_cast<float>(width) / 2.0f;
        destY -= static_cast<float>(height) / 2.0f;
    }

    const float imgW = static_cast<float>(getWidth());
    const float imgH = static_cast<float>(getHeight());
    const float p = static_cast<float>(padding);
    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);

    SpriteParams shaderParams;
    shaderParams.premult = premultiplied ? 1.0f : 0.0f;
    shaderParams.texWidth = imgW;
    shaderParams.texHeight = imgH;

    auto drawSlice = [&](float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh) {
        const float u0 = sx / imgW, v0 = sy / imgH;
        const float u1 = (sx + sw) / imgW, v1 = (sy + sh) / imgH;
        const TexturedVertex quad[4] = {
            {dx, dy, u0, v0},
            {dx + dw, dy, u1, v0},
            {dx + dw, dy + dh, u1, v1},
            {dx, dy + dh, u0, v1}};
        renderer->drawTexturedQuad(texture, smoothScaling, SpriteBlend::Alpha, quad, shaderParams);
    };

    drawSlice(0, 0, p, p, destX, destY, p, p);
    drawSlice(p, 0, imgW - p * 2, p, destX + p, destY, w - p * 2, p);
    drawSlice(imgW - p, 0, p, p, destX + w - p, destY, p, p);

    drawSlice(0, p, p, imgH - p * 2, destX, destY + p, p, h - p * 2);
    drawSlice(p, p, imgW - p * 2, imgH - p * 2, destX + p, destY + p, w - p * 2, h - p * 2);
    drawSlice(imgW - p, p, p, imgH - p * 2, destX + w - p, destY + p, p, h - p * 2);

    drawSlice(0, imgH - p, p, p, destX, destY + h - p, p, p);
    drawSlice(p, imgH - p, imgW - p * 2, p, destX + p, destY + h - p, w - p * 2, p);
    drawSlice(imgW - p, imgH - p, p, p, destX + w - p, destY + h - p, p, p);
}
