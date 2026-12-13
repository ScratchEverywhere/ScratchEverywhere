#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include "image.hpp"
#include "renderer_metal.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <log.hpp>
#include <runtime.hpp>
#include <unordered_map>
#include <utility>

static constexpr int kPenSamples = 4;
static constexpr size_t kMaxInlineVertexBytes = 4096;
static constexpr size_t kPenBatchFlushVertices = 6000;

namespace {

void push(std::vector<SolidVertex> &out, float x, float y, float r, float g, float b, float a) {
    out.push_back({x, y, r, g, b, a});
}

int segmentsForRadius(float radius, int maxSegments) {
    constexpr int kMinSegments = 6;
    const int segments = static_cast<int>(std::ceil(radius * 1.5f));
    return std::clamp(segments, kMinSegments, maxSegments);
}

void appendCircle(std::vector<SolidVertex> &out, float cx, float cy, float radius, float r, float g, float b, float a, int segments = -1) {
    if (segments <= 0) segments = segmentsForRadius(radius, 24);
    const float twoPi = 2.0f * static_cast<float>(M_PI);

    static std::unordered_map<int, std::vector<std::pair<float, float>>> unitTables;
    auto unitIt = unitTables.find(segments);
    if (unitIt == unitTables.end()) {
        std::vector<std::pair<float, float>> table(segments + 1);
        for (int i = 1; i <= segments; ++i) {
            const float angle = i * twoPi / segments;
            table[i] = {std::cos(angle), std::sin(angle)};
        }
        unitIt = unitTables.emplace(segments, std::move(table)).first;
    }
    const auto &unit = unitIt->second;

    float prevX = cx + radius, prevY = cy;
    out.reserve(out.size() + segments * 3);
    for (int i = 1; i <= segments; ++i) {
        const float curX = cx + unit[i].first * radius;
        const float curY = cy + unit[i].second * radius;
        push(out, cx, cy, r, g, b, a);
        push(out, prevX, prevY, r, g, b, a);
        push(out, curX, curY, r, g, b, a);
        prevX = curX;
        prevY = curY;
    }
}

void appendCapsule(std::vector<SolidVertex> &out, float x1, float y1, float x2, float y2, float radius, float r, float g, float b, float a, int capSegments = -1) {
    if (capSegments <= 0) capSegments = segmentsForRadius(radius, 12);

    const float dx = x2 - x1, dy = y2 - y1;
    const float length = std::sqrt(dx * dx + dy * dy);

    if (length <= 0.001f) {
        appendCircle(out, x1, y1, radius, r, g, b, a, capSegments * 2);
        return;
    }

    if (radius <= 0.75f) {
        const float ux = dx / length * radius, uy = dy / length * radius;
        const float ax = x1 - ux - uy, ay = y1 - uy + ux, bx = x1 - ux + uy, by = y1 - uy - ux;
        const float cx = x2 + ux + uy, cy = y2 + uy - ux, ex = x2 + ux - uy, ey = y2 + uy + ux;
        push(out, ax, ay, r, g, b, a);
        push(out, bx, by, r, g, b, a);
        push(out, ex, ey, r, g, b, a);
        push(out, ax, ay, r, g, b, a);
        push(out, ex, ey, r, g, b, a);
        push(out, cx, cy, r, g, b, a);
        return;
    }

    const float phi = std::atan2(dy, dx);
    std::vector<float> ring;
    ring.reserve(((capSegments + 1) * 2 + 1) * 2);

    const float startAngle2 = phi - static_cast<float>(M_PI_2);
    for (int i = 0; i <= capSegments; ++i) {
        const float angle = startAngle2 + (i * static_cast<float>(M_PI) / capSegments);
        ring.push_back(x2 + std::cos(angle) * radius);
        ring.push_back(y2 + std::sin(angle) * radius);
    }

    const float startAngle1 = phi + static_cast<float>(M_PI_2);
    for (int i = 0; i <= capSegments; ++i) {
        const float angle = startAngle1 + (i * static_cast<float>(M_PI) / capSegments);
        ring.push_back(x1 + std::cos(angle) * radius);
        ring.push_back(y1 + std::sin(angle) * radius);
    }

    const float centerX = (x1 + x2) * 0.5f, centerY = (y1 + y2) * 0.5f;
    const size_t ringCount = ring.size() / 2;
    out.reserve(out.size() + ringCount * 3);
    for (size_t i = 0; i < ringCount; ++i) {
        const size_t next = (i + 1) % ringCount;
        push(out, centerX, centerY, r, g, b, a);
        push(out, ring[i * 2], ring[i * 2 + 1], r, g, b, a);
        push(out, ring[next * 2], ring[next * 2 + 1], r, g, b, a);
    }
}

} // namespace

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

    openPenPass(true);
    closePenPass();
    penGeneration++;
    return true;
}

void Renderer_Metal::destroyPenCanvas() {
    penBatch.clear();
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
    penColorPixels.clear();
    penColorW = penColorH = 0;
}

void Renderer_Metal::openPenPass(bool clear) {
    if (!penTexture || !penMSTexture) return;
    if (penEncoder) {
        if (!clear) return;
        closePenPass();
    }

    NS::AutoreleasePool *pool = NS::AutoreleasePool::alloc()->init();

    MTL::RenderPassDescriptor *pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    MTL::RenderPassColorAttachmentDescriptor *color = pass->colorAttachments()->object(0);
    color->setTexture(penMSTexture);
    color->setResolveTexture(penTexture);
    color->setLoadAction(clear ? MTL::LoadActionClear : MTL::LoadActionLoad);
    color->setStoreAction(MTL::StoreActionStoreAndMultisampleResolve);
    color->setClearColor(MTL::ClearColor::Make(0.0, 0.0, 0.0, 0.0));

    penCommandBuffer = queue->commandBuffer()->retain();
    penEncoder = penCommandBuffer->renderCommandEncoder(pass)->retain();

    pool->release();
}

void Renderer_Metal::closePenPass() {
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

    penEncoder->setRenderPipelineState(penSolidPipeline);

    const size_t bytes = penBatch.size() * sizeof(SolidVertex);
    if (bytes <= kMaxInlineVertexBytes) {
        penEncoder->setVertexBytes(penBatch.data(), bytes, 0);
    } else {
        MTL::Buffer *buffer = device->newBuffer(penBatch.data(), bytes, MTL::ResourceStorageModeShared);
        penEncoder->setVertexBuffer(buffer, 0, 0);
        buffer->release();
    }

    const float viewSize[2] = {static_cast<float>(penWidth), static_cast<float>(penHeight)};
    penEncoder->setVertexBytes(viewSize, sizeof(viewSize), 1);
    penEncoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(penBatch.size()));

    penBatch.clear();
}

void Renderer_Metal::penBegin() {
    penGeneration++;
    openPenPass(false);
}

static bool rectOverlapsCanvas(float minX, float minY, float maxX, float maxY, int width, int height) {
    return maxX >= 0.0f && maxY >= 0.0f && minX <= static_cast<float>(width) && minY <= static_cast<float>(height);
}

void Renderer_Metal::penClear() {
    if (!penTexture) return;
    penBatch.clear();
    openPenPass(true);
    closePenPass();
    penGeneration++;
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
    const float px1 = static_cast<float>((x1 + penOffset) * scale + penWidth / 2.0);
    const float py1 = static_cast<float>(-(y1 + penOffset) * scale + penHeight / 2.0);
    const float px2 = static_cast<float>((x2 + penOffset) * scale + penWidth / 2.0);
    const float py2 = static_cast<float>(-(y2 + penOffset) * scale + penHeight / 2.0);
    const float radius = static_cast<float>((sprite->penData.size / 2.0) * scale);

    if (!rectOverlapsCanvas(std::min(px1, px2) - radius, std::min(py1, py2) - radius,
                            std::max(px1, px2) + radius, std::max(py1, py2) + radius, penWidth, penHeight))
        return;

    const ColorRGBA rgb = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - static_cast<float>(sprite->penData.color.transparency)) / 100.0f;

    penBegin();
    appendCapsule(penBatch, px1, py1, px2, py2, radius, rgb.r / 255.0f, rgb.g / 255.0f, rgb.b / 255.0f, alpha);
    if (penBatch.size() > kPenBatchFlushVertices) flushPenBatch();
}

void Renderer_Metal::penDotAccurate(Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    if (!penTexture) return;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    const float px = static_cast<float>((sprite->xPosition + penOffset) * scale + penWidth / 2.0);
    const float py = static_cast<float>(-(sprite->yPosition + penOffset) * scale + penHeight / 2.0);
    const float radius = static_cast<float>((sprite->penData.size / 2.0) * scale);

    if (!rectOverlapsCanvas(px - radius, py - radius, px + radius, py + radius, penWidth, penHeight)) return;

    const ColorRGBA rgb = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - static_cast<float>(sprite->penData.color.transparency)) / 100.0f;

    penBegin();
    appendCircle(penBatch, px, py, radius, rgb.r / 255.0f, rgb.g / 255.0f, rgb.b / 255.0f, alpha);
    if (penBatch.size() > kPenBatchFlushVertices) flushPenBatch();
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
    params.opacity = 1.0f - std::clamp(sprite->ghostEffect, 0.0f, 100.0f) * 0.01f;
    params.brightness = sprite->brightnessEffect;
    params.blend = true;

    penBegin();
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

void Renderer_Metal::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    if (!penTexture) {
        penColorPixels.clear();
        penColorW = penColorH = 0;
        return;
    }

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    int x0 = std::clamp(static_cast<int>(std::floor(minX * scale + penWidth / 2.0)) - 1, 0, penWidth);
    int x1 = std::clamp(static_cast<int>(std::ceil(maxX * scale + penWidth / 2.0)) + 2, 0, penWidth);
    int rowLo = std::clamp(static_cast<int>(std::floor(-maxY * scale + penHeight / 2.0)) - 2, 0, penHeight);
    int rowHi = std::clamp(static_cast<int>(std::ceil(-minY * scale + penHeight / 2.0)) + 2, 0, penHeight);
    if (x1 <= x0 || rowHi <= rowLo) {
        penColorPixels.clear();
        penColorW = penColorH = 0;
        return;
    }

    if (penColorGeneration == penGeneration && !penColorPixels.empty()) {
        if (x0 >= penColorX && x1 <= penColorX + penColorW && rowLo >= penColorRow && rowHi <= penColorRow + penColorH) return;
        x0 = 0;
        x1 = penWidth;
        rowLo = 0;
        rowHi = penHeight;
    }

    closePenPass();

    penColorX = x0;
    penColorRow = rowLo;
    penColorW = x1 - x0;
    penColorH = rowHi - rowLo;

    const size_t bytesPerRow = static_cast<size_t>(penColorW) * 4;
    const size_t bytes = bytesPerRow * penColorH;

    NS::AutoreleasePool *pool = NS::AutoreleasePool::alloc()->init();
    MTL::Buffer *readback = device->newBuffer(bytes, MTL::ResourceStorageModeShared);
    MTL::CommandBuffer *commands = queue->commandBuffer();
    MTL::BlitCommandEncoder *blit = commands->blitCommandEncoder();
    blit->copyFromTexture(penTexture, 0, 0, MTL::Origin::Make(penColorX, penColorRow, 0), MTL::Size::Make(penColorW, penColorH, 1),
                          readback, 0, bytesPerRow, bytes);
    blit->endEncoding();
    commands->commit();
    commands->waitUntilCompleted();

    penColorPixels.resize(bytes);
    std::memcpy(penColorPixels.data(), readback->contents(), bytes);
    readback->release();
    pool->release();

    penColorGeneration = penGeneration;
}

bool Renderer_Metal::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    if (penColorPixels.empty()) return false;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    const int px = static_cast<int>(std::floor(x * scale + penWidth / 2.0)) - penColorX;
    const int row = static_cast<int>(std::floor(-y * scale + penHeight / 2.0)) - penColorRow;
    if (px < 0 || row < 0 || px >= penColorW || row >= penColorH) return false;

    const uint8_t *pixel = &penColorPixels[(static_cast<size_t>(row) * penColorW + px) * 4];
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    a = static_cast<uint8_t>(std::lround(std::sqrt(pixel[3] / 255.0) * 255.0));
    return a != 0;
}
