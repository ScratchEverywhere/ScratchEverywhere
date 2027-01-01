#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include "image.hpp"
#include "renderer_metal.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <log.hpp>
#include <penLine.hpp>
#include <runtime.hpp>
#include <utility>

static constexpr int kPenSamples = 4;
static constexpr size_t kMaxInlineVertexBytes = 4096;
static constexpr size_t kPenBatchFlushLines = 4096;

bool Renderer_Metal::createPenCanvas() {
    if (!device || !queue) return false;

    if (Scratch::hqpen) {
        const int renderWidth = window ? window->getWidth() : 480;
        const int renderHeight = window ? window->getHeight() : 360;
        if (renderWidth <= 0 || renderHeight <= 0) return false;
        if (Scratch::projectWidth / static_cast<double>(renderWidth) < Scratch::projectHeight / static_cast<double>(renderHeight)) {
            penWidth = Scratch::projectWidth * (renderHeight / static_cast<double>(Scratch::projectHeight));
            penHeight = renderHeight;
        } else {
            penWidth = renderWidth;
            penHeight = Scratch::projectHeight * (renderWidth / static_cast<double>(Scratch::projectWidth));
        }
    } else {
        penWidth = Scratch::projectWidth;
        penHeight = Scratch::projectHeight;
    }
    penWidth = std::max(penWidth, 1);
    penHeight = std::max(penHeight, 1);

    NS::AutoreleasePool *pool = NS::AutoreleasePool::alloc()->init();

    MTL::TextureDescriptor *resolved = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRGBA8Unorm, penWidth, penHeight, false);
    resolved->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    resolved->setStorageMode(MTL::StorageModePrivate);
    penTexture = device->newTexture(resolved);

    MTL::TextureDescriptor *multisampled = MTL::TextureDescriptor::alloc()->init();
    multisampled->setTextureType(MTL::TextureType2DMultisample);
    multisampled->setPixelFormat(MTL::PixelFormatRGBA8Unorm);
    multisampled->setWidth(penWidth);
    multisampled->setHeight(penHeight);
    multisampled->setSampleCount(kPenSamples);
    multisampled->setUsage(MTL::TextureUsageRenderTarget);
    multisampled->setStorageMode(MTL::StorageModePrivate);
    penMSTexture = device->newTexture(multisampled);
    multisampled->release();

    pool->release();

    if (!penTexture || !penMSTexture) {
        Log::logError("[Metal] Failed to create the pen canvas.");
        destroyPenCanvas();
        return false;
    }

    penClearPending = true;
    closePenPass();
    penColorCache.invalidate();
    return true;
}

void Renderer_Metal::destroyPenCanvas() {
    penBatch.clear();
    penClearPending = false;
    closePenPass();
    if (penTexture) {
        penTexture->release();
        penTexture = nullptr;
    }
    if (penMSTexture) {
        penMSTexture->release();
        penMSTexture = nullptr;
    }
    penWidth = penHeight = 0;
    penColorCache.release();
}

void Renderer_Metal::openPenPass() {
    if (penEncoder || !penTexture || !penMSTexture) return;

    NS::AutoreleasePool *pool = NS::AutoreleasePool::alloc()->init();

    MTL::RenderPassDescriptor *pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    MTL::RenderPassColorAttachmentDescriptor *color = pass->colorAttachments()->object(0);
    color->setTexture(penMSTexture);
    color->setResolveTexture(penTexture);
    color->setLoadAction(penClearPending ? MTL::LoadActionClear : MTL::LoadActionLoad);
    penClearPending = false;
    color->setStoreAction(MTL::StoreActionStoreAndMultisampleResolve);
    color->setClearColor(MTL::ClearColor::Make(0.0, 0.0, 0.0, 0.0));

    penCommandBuffer = queue->commandBuffer()->retain();
    penEncoder = penCommandBuffer->renderCommandEncoder(pass)->retain();

    pool->release();
}

void Renderer_Metal::closePenPass() {
    if (!penEncoder && penClearPending) openPenPass();
    if (!penEncoder) return;

    flushPenBatch();
    penEncoder->endEncoding();
    penCommandBuffer->commit();

    penEncoder->release();
    penCommandBuffer->release();
    penEncoder = nullptr;
    penCommandBuffer = nullptr;
}

void Renderer_Metal::flushPenBatch() {
    if (penBatch.empty()) return;
    if (!penEncoder) {
        penBatch.clear();
        return;
    }

    penEncoder->setRenderPipelineState(penLinePipeline);

    const size_t bytes = penBatch.size() * sizeof(PenLine);
    if (bytes <= kMaxInlineVertexBytes) {
        penEncoder->setVertexBytes(penBatch.data(), bytes, 0);
    } else {
        MTL::Buffer *buffer = device->newBuffer(penBatch.data(), bytes, MTL::ResourceStorageModeShared);
        penEncoder->setVertexBuffer(buffer, 0, 0);
        buffer->release();
    }

    const float viewSize[2] = {static_cast<float>(penWidth), static_cast<float>(penHeight)};
    penEncoder->setVertexBytes(viewSize, sizeof(viewSize), 1);
    penEncoder->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4), NS::UInteger(penBatch.size()));

    penBatch.clear();
}

void Renderer_Metal::penBegin(float minX, float minY, float maxX, float maxY) {
    penColorCache.drew(minX, minY, maxX, maxY);
    openPenPass();
}

static bool rectOverlapsCanvas(float minX, float minY, float maxX, float maxY, int width, int height) {
    return maxX >= 0.0f && maxY >= 0.0f && minX <= static_cast<float>(width) && minY <= static_cast<float>(height);
}

void Renderer_Metal::penClear() {
    if (!penTexture) return;
    penBatch.clear();
    closePenPass();
    penClearPending = true;
    penColorCache.invalidate();
}

void Renderer_Metal::cleanupPen() {
    destroyPenCanvas();
}

void Renderer_Metal::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    penMoveAccurate(x1, y1, x2, y2, sprite);
}

void Renderer_Metal::penDotFast(Sprite *sprite) {
    penDotAccurate(sprite);
}

void Renderer_Metal::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    if (!penTexture) return;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    double px1 = (x1 + penOffset) * scale + penWidth / 2.0;
    double py1 = -(y1 + penOffset) * scale + penHeight / 2.0;
    double px2 = (x2 + penOffset) * scale + penWidth / 2.0;
    double py2 = -(y2 + penOffset) * scale + penHeight / 2.0;
    const float radius = static_cast<float>((sprite->penData.size / 2.0) * scale);

    // Far off-canvas ends would lose precision as floats.
    const float reach = radius + 1.0f;
    if (!clipSegmentToRect(px1, py1, px2, py2, -reach, -reach, penWidth + reach, penHeight + reach)) return;

    appendPenLine(sprite, px1, py1, px2, py2, radius);
}

void Renderer_Metal::penDotAccurate(Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    if (!penTexture) return;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    const double px = (sprite->xPosition + penOffset) * scale + penWidth / 2.0;
    const double py = -(sprite->yPosition + penOffset) * scale + penHeight / 2.0;
    const float radius = static_cast<float>((sprite->penData.size / 2.0) * scale);

    appendPenLine(sprite, px, py, px, py, radius);
}

void Renderer_Metal::appendPenLine(Sprite *sprite, double x0, double y0, double x1, double y1, float radius) {
    const float reach = radius + 1.0f;
    const float minX = static_cast<float>(std::min(x0, x1)) - reach, minY = static_cast<float>(std::min(y0, y1)) - reach;
    const float maxX = static_cast<float>(std::max(x0, x1)) + reach, maxY = static_cast<float>(std::max(y0, y1)) + reach;
    if (!rectOverlapsCanvas(minX, minY, maxX, maxY, penWidth, penHeight)) return;

    const ColorRGBA rgb = sprite->penData.color.rgb();
    const float alpha = (100.0f - static_cast<float>(sprite->penData.color.transparency)) / 100.0f;

    penBegin(minX, minY, maxX, maxY);
    penBatch.push_back({static_cast<float>(x0 - penWidth / 2.0), static_cast<float>(y0 - penHeight / 2.0),
                        static_cast<float>(x1 - x0), static_cast<float>(y1 - y0), radius, rgb.r / 255.0f, rgb.g / 255.0f, rgb.b / 255.0f, alpha});
    if (penBatch.size() >= kPenBatchFlushLines) flushPenBatch();
}

void Renderer_Metal::penStamp(Sprite *sprite) {
    if (!penTexture) return;

    const auto imgFind = Scratch::costumeImages.find(sprite->costumes[sprite->currentCostume].fullName);
    if (imgFind == Scratch::costumeImages.end()) {
        Log::logWarning("Invalid Image for Stamp");
        return;
    }
    Image *image = imgFind->second.get();

    const bool isSVG = sprite->costumes[sprite->currentCostume].isSVG;
    Render::calculateRenderPosition(sprite, isSVG);

    const auto cords = Scratch::screenToScratchCoords(sprite->renderInfo.renderX, sprite->renderInfo.renderY, getWidth(), getHeight());
    float penX = static_cast<float>(cords.first + Scratch::projectWidth / 2.0);
    float penY = static_cast<float>(-cords.second + Scratch::projectHeight / 2.0);

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    if (Scratch::hqpen) {
        penX *= static_cast<float>(scale);
        penY *= static_cast<float>(scale);
    }

    const Costume &costume = sprite->costumes[sprite->currentCostume];
    const float renderScale = Scratch::hqpen ? sprite->renderInfo.renderScaleY : (sprite->size / 100.0f) / costume.bitmapResolution;

    const float halfDiag = 0.5f * std::sqrt(static_cast<float>(image->getWidth() * image->getWidth() + image->getHeight() * image->getHeight())) * std::abs(renderScale);
    if (!rectOverlapsCanvas(penX - halfDiag, penY - halfDiag, penX + halfDiag, penY + halfDiag, penWidth, penHeight)) return;

    ImageRenderParams params;
    params.centered = true;
    params.x = penX;
    params.y = penY;
    params.scale = renderScale;
    params.rotation = sprite->renderInfo.renderRotation;
    params.flip = (sprite->rotationStyle == sprite->LEFT_RIGHT && sprite->rotation < 0);
    params.opacity = 1.0f - std::clamp(sprite->ghostEffect, 0.0, 100.0) * 0.01f;
    params.brightness = sprite->brightnessEffect;
    params.colorEffect = sprite->colorEffect;
    params.fisheyeEffect = sprite->fisheyeEffect;
    params.whirlEffect = sprite->whirlEffect;
    params.pixelateEffect = sprite->pixelateEffect;
    params.mosaicEffect = sprite->mosaicEffect;
    params.blend = true;

    penBegin(-INFINITY, -INFINITY, INFINITY, INFINITY);
    flushPenBatch();

    MTL::RenderCommandEncoder *savedEncoder = encoder;
    const int savedWidth = frameWidth, savedHeight = frameHeight;
    encoder = penEncoder;
    frameWidth = penWidth;
    frameHeight = penHeight;
    penTargetActive = true;

    image->render(params);

    penTargetActive = false;
    encoder = savedEncoder;
    frameWidth = savedWidth;
    frameHeight = savedHeight;
}

void Renderer_Metal::renderPenLayer() {
    if (!penTexture || !encoder) return;

    const float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;
    const float windowAspect = static_cast<float>(getWidth()) / getHeight();

    float drawW, drawH, drawX, drawY;
    if (windowAspect > projectAspect) {
        drawH = static_cast<float>(getHeight());
        drawW = drawH * projectAspect;
        drawX = (getWidth() - drawW) / 2.0f;
        drawY = 0;
    } else {
        drawW = static_cast<float>(getWidth());
        drawH = drawW / projectAspect;
        drawX = 0;
        drawY = (getHeight() - drawH) / 2.0f;
    }

    const TexturedVertex quad[4] = {
        {drawX, drawY, 0.0f, 0.0f},
        {drawX + drawW, drawY, 1.0f, 0.0f},
        {drawX + drawW, drawY + drawH, 1.0f, 1.0f},
        {drawX, drawY + drawH, 0.0f, 1.0f}};

    SpriteParams params;
    params.texWidth = static_cast<float>(penWidth);
    params.texHeight = static_cast<float>(penHeight);
    const bool smooth = drawW < static_cast<float>(penWidth);
    drawTexturedQuad(penTexture, smooth, SpriteBlend::Premultiplied, quad, params);
}

size_t Renderer_Metal::penColorBytes() const { return penColorCache.bytes(); }
void Renderer_Metal::releasePenColor() { penColorCache.release(); }

void Renderer_Metal::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    if (!penTexture) return;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    const int x0 = std::clamp(static_cast<int>(std::floor(minX * scale + penWidth / 2.0)) - 1, 0, penWidth);
    const int x1 = std::clamp(static_cast<int>(std::ceil(maxX * scale + penWidth / 2.0)) + 2, 0, penWidth);
    const int rowLo = std::clamp(static_cast<int>(std::floor(-maxY * scale + penHeight / 2.0)) - 2, 0, penHeight);
    const int rowHi = std::clamp(static_cast<int>(std::ceil(-minY * scale + penHeight / 2.0)) + 2, 0, penHeight);

    penColorCache.require(penWidth, penHeight, x0, rowLo, x1, rowHi, [this](const PenColorCache::Rect &area, uint8_t *pixels) {
        closePenPass();

        const size_t bytesPerRow = static_cast<size_t>(area.w) * 4;
        const size_t bytes = bytesPerRow * area.h;

        NS::AutoreleasePool *pool = NS::AutoreleasePool::alloc()->init();
        MTL::Buffer *readback = device->newBuffer(bytes, MTL::ResourceStorageModeShared);
        if (!readback) {
            pool->release();
            return false;
        }
        MTL::CommandBuffer *commands = queue->commandBuffer();
        MTL::BlitCommandEncoder *blit = commands->blitCommandEncoder();
        blit->copyFromTexture(penTexture, 0, 0, MTL::Origin::Make(area.x, area.y, 0), MTL::Size::Make(area.w, area.h, 1),
                              readback, 0, bytesPerRow, bytes);
        blit->endEncoding();
        commands->commit();
        commands->waitUntilCompleted();

        std::memcpy(pixels, readback->contents(), bytes);
        readback->release();
        pool->release();
        return true;
    });
}

bool Renderer_Metal::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    if (!penTexture) return false;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    const int px = static_cast<int>(std::floor(x * scale + penWidth / 2.0));
    const int row = static_cast<int>(std::floor(-y * scale + penHeight / 2.0));
    const uint8_t *pixel = penColorCache.pixel(px, row);
    if (pixel == nullptr) return false;
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    a = pixel[3];
    return a != 0;
}
