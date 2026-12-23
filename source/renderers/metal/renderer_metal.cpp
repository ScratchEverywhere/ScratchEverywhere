#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

#include "interpolation.hpp"
#include "menuManager.hpp"
#include "metal_shaders.hpp"
#include "renderer_metal.hpp"
#include "speech_manager_metal.hpp"
#include "text.hpp"
#include "window.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <log.hpp>
#include <runtime.hpp>
#include <thread>
#include <vector>
#include <windowing/cocoa/window_cocoa.hpp>

static constexpr MTL::PixelFormat kDrawablePixelFormat = MTL::PixelFormatBGRA8Unorm;

static constexpr size_t kMaxInlineVertexBytes = 4096;

Renderer_Metal::Renderer_Metal() {
    constexpr int windowWidth = 480;
    constexpr int windowHeight = 360;

    window = createWindow(windowWidth, windowHeight, "Scratch Everywhere!", WindowingBackends::Cocoa);
    if (window->error.has_value()) {
        error = "Failed to init window: " + window->error.value();
        delete window;
        window = nullptr;
        return;
    }

    NS::AutoreleasePool *pool = NS::AutoreleasePool::alloc()->init();

    device = MTL::CreateSystemDefaultDevice();
    if (!device) {
        error = "No Metal device available.";
        pool->release();
        return;
    }
    Log::log(std::string("Metal device: ") + device->name()->utf8String());

    queue = device->newCommandQueue();
    if (!queue) {
        error = "Failed to create Metal command queue.";
        pool->release();
        return;
    }

    layer = reinterpret_cast<CA::MetalLayer *>(static_cast<WindowCocoa *>(window)->getMetalLayer());
    if (!layer) {
        error = "Window has no CAMetalLayer.";
        pool->release();
        return;
    }
    layer->setDevice(device);
    layer->setPixelFormat(kDrawablePixelFormat);
    layer->setFramebufferOnly(true);

    if (!createPipelines()) {
        pool->release();
        return;
    }

    static_cast<WindowCocoa *>(window)->setLiveResizeHandler([this] { redrawForLiveResize(); });

    pool->release();
}

void Renderer_Metal::redrawForLiveResize() {
    if (hasFrameBegan) return;

    if (overlayRedraw) {
        overlayRedraw();
        return;
    }

    if (!Scratch::sprites.empty()) {
        renderSprites();
        return;
    }

    auto menu = MenuManager::loadedMenus.find(MenuManager::currentMenu);
    if (menu == MenuManager::loadedMenus.end() || !menu->second) return;

    beginFrame(1, 68, 44, 66);
    MenuManager::render();
    endFrame(false);
}

static MTL::RenderPipelineState *makePipeline(MTL::Device *device, const char *source, const char *vertexName, const char *fragmentName, SpriteBlend blend, MTL::PixelFormat pixelFormat, int sampleCount, std::string &errorOut) {
    NS::Error *compileError = nullptr;
    MTL::Library *library = device->newLibrary(NS::String::string(source, NS::UTF8StringEncoding), nullptr, &compileError);
    if (!library) {
        errorOut = std::string("Failed to compile Metal shaders: ") + (compileError ? compileError->localizedDescription()->utf8String() : "unknown error");
        return nullptr;
    }

    MTL::Function *vertexFunction = library->newFunction(NS::String::string(vertexName, NS::UTF8StringEncoding));
    MTL::Function *fragmentFunction = library->newFunction(NS::String::string(fragmentName, NS::UTF8StringEncoding));

    MTL::RenderPipelineDescriptor *descriptor = MTL::RenderPipelineDescriptor::alloc()->init();
    descriptor->setVertexFunction(vertexFunction);
    descriptor->setFragmentFunction(fragmentFunction);

    MTL::RenderPipelineColorAttachmentDescriptor *color = descriptor->colorAttachments()->object(0);
    color->setPixelFormat(pixelFormat);
    descriptor->setRasterSampleCount(sampleCount);
    color->setBlendingEnabled(blend != SpriteBlend::Opaque);
    if (blend != SpriteBlend::Opaque) {
        const MTL::BlendFactor source = blend == SpriteBlend::Alpha ? MTL::BlendFactorSourceAlpha : MTL::BlendFactorOne;
        color->setRgbBlendOperation(MTL::BlendOperationAdd);
        color->setAlphaBlendOperation(MTL::BlendOperationAdd);
        color->setSourceRGBBlendFactor(source);
        color->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        color->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        color->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
    }

    NS::Error *pipelineError = nullptr;
    MTL::RenderPipelineState *pipeline = device->newRenderPipelineState(descriptor, &pipelineError);

    descriptor->release();
    vertexFunction->release();
    fragmentFunction->release();
    library->release();

    if (!pipeline) {
        errorOut = std::string("Failed to create Metal pipeline: ") + (pipelineError ? pipelineError->localizedDescription()->utf8String() : "unknown error");
    }
    return pipeline;
}

static MTL::SamplerState *makeSampler(MTL::Device *device, bool linear) {
    MTL::SamplerDescriptor *descriptor = MTL::SamplerDescriptor::alloc()->init();
    const MTL::SamplerMinMagFilter filter = linear ? MTL::SamplerMinMagFilterLinear : MTL::SamplerMinMagFilterNearest;
    descriptor->setMinFilter(filter);
    descriptor->setMagFilter(filter);
    descriptor->setMipFilter(linear ? MTL::SamplerMipFilterLinear : MTL::SamplerMipFilterNotMipmapped);
    descriptor->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
    descriptor->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
    MTL::SamplerState *sampler = device->newSamplerState(descriptor);
    descriptor->release();
    return sampler;
}

bool Renderer_Metal::createPipelines() {
    std::string failure;
    constexpr MTL::PixelFormat penFormat = MTL::PixelFormatRGBA8Unorm;
    constexpr int penSamples = 4;
    frameSamples = device->supportsTextureSampleCount(4) ? 4 : 1;

    solidPipeline = makePipeline(device, kMetalSolidShader, "solid_vertex", "solid_fragment", SpriteBlend::Alpha, kDrawablePixelFormat, frameSamples, failure);
    if (solidPipeline) spriteBlendPipeline = makePipeline(device, kMetalSpriteShader, "sprite_vertex", "sprite_fragment", SpriteBlend::Alpha, kDrawablePixelFormat, frameSamples, failure);
    if (spriteBlendPipeline) spriteOpaquePipeline = makePipeline(device, kMetalSpriteShader, "sprite_vertex", "sprite_fragment", SpriteBlend::Opaque, kDrawablePixelFormat, frameSamples, failure);
    if (spriteOpaquePipeline) spritePremultipliedPipeline = makePipeline(device, kMetalSpriteShader, "sprite_vertex", "sprite_fragment", SpriteBlend::Premultiplied, kDrawablePixelFormat, frameSamples, failure);
    if (spritePremultipliedPipeline) textPipeline = makePipeline(device, kMetalTextShader, "text_vertex", "text_fragment", SpriteBlend::Alpha, kDrawablePixelFormat, frameSamples, failure);
    if (textPipeline) penSolidPipeline = makePipeline(device, kMetalSolidShader, "solid_vertex", "solid_fragment", SpriteBlend::Alpha, penFormat, penSamples, failure);
    if (penSolidPipeline) penSpritePipeline = makePipeline(device, kMetalSpriteShader, "sprite_vertex", "sprite_fragment", SpriteBlend::Alpha, penFormat, penSamples, failure);
    if (!penSpritePipeline) {
        error = failure;
        return false;
    }

    nearestSampler = makeSampler(device, false);
    linearSampler = makeSampler(device, true);
    if (!nearestSampler || !linearSampler) {
        error = "Failed to create Metal samplers.";
        return false;
    }
    return true;
}

Renderer_Metal::~Renderer_Metal() {
    if (hasFrameBegan) endFrame(false);

    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }

    TextObject::cleanupText();
    destroyPenCanvas();

    if (frameMSTexture) {
        frameMSTexture->release();
        frameMSTexture = nullptr;
    }

    for (auto *pipeline : {&solidPipeline, &spriteBlendPipeline, &spriteOpaquePipeline, &spritePremultipliedPipeline, &textPipeline, &penSolidPipeline, &penSpritePipeline}) {
        if (*pipeline) {
            (*pipeline)->release();
            *pipeline = nullptr;
        }
    }
    for (auto *sampler : {&nearestSampler, &linearSampler}) {
        if (*sampler) {
            (*sampler)->release();
            *sampler = nullptr;
        }
    }
    if (queue) {
        queue->release();
        queue = nullptr;
    }
    layer = nullptr;
    if (device) {
        device->release();
        device = nullptr;
    }

    if (window) {
        window->cleanup();
        delete window;
        window = nullptr;
    }
}

bool Renderer_Metal::initPen() {
    if (penTexture) return true;
    return createPenCanvas();
}

void Renderer_Metal::setRenderTarget(void *renderTarget, int width, int height) {
}

void Renderer_Metal::clearRenderTarget() {
}

bool Renderer_Metal::createSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerMetal();
    return speechManager != nullptr;
}

SpeechManager *Renderer_Metal::getSpeechManager() {
    return speechManager;
}

void Renderer_Metal::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

void Renderer_Metal::ensureFrameMSTexture(int width, int height) {
    if (frameMSTexture && static_cast<int>(frameMSTexture->width()) == width && static_cast<int>(frameMSTexture->height()) == height) return;

    if (frameMSTexture) {
        frameMSTexture->release();
        frameMSTexture = nullptr;
    }

    MTL::TextureDescriptor *descriptor = MTL::TextureDescriptor::alloc()->init();
    descriptor->setTextureType(MTL::TextureType2DMultisample);
    descriptor->setPixelFormat(kDrawablePixelFormat);
    descriptor->setWidth(width);
    descriptor->setHeight(height);
    descriptor->setSampleCount(frameSamples);
    descriptor->setUsage(MTL::TextureUsageRenderTarget);
    descriptor->setStorageMode(device->supportsFamily(MTL::GPUFamilyApple1) ? MTL::StorageModeMemoryless : MTL::StorageModePrivate);
    frameMSTexture = device->newTexture(descriptor);
    descriptor->release();
}

void Renderer_Metal::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (hasFrameBegan || !layer) return;
    closePenPass();
    hasFrameBegan = true;

    framePool = NS::AutoreleasePool::alloc()->init();

    if (window->getWidth() <= 0 || window->getHeight() <= 0) return;
    if (!static_cast<WindowCocoa *>(window)->isVisible()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        return;
    }

    drawable = layer->nextDrawable();
    if (!drawable) return;

    MTL::RenderPassDescriptor *pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    MTL::RenderPassColorAttachmentDescriptor *color = pass->colorAttachments()->object(0);
    frameWidth = static_cast<int>(drawable->texture()->width());
    frameHeight = static_cast<int>(drawable->texture()->height());
    if (frameSamples > 1) {
        ensureFrameMSTexture(frameWidth, frameHeight);
        color->setTexture(frameMSTexture);
        color->setResolveTexture(drawable->texture());
        color->setStoreAction(MTL::StoreActionMultisampleResolve);
    } else {
        color->setTexture(drawable->texture());
        color->setStoreAction(MTL::StoreActionStore);
    }
    color->setLoadAction(MTL::LoadActionClear);
    color->setClearColor(MTL::ClearColor::Make(colorR / 255.0, colorG / 255.0, colorB / 255.0, 1.0));

    commandBuffer = queue->commandBuffer();
    encoder = commandBuffer->renderCommandEncoder(pass);

    applyClip();
}

void Renderer_Metal::endFrame(bool shouldFlush) {
    if (!hasFrameBegan) return;

    if (encoder) encoder->endEncoding();
    if (commandBuffer) {
        if (drawable) commandBuffer->presentDrawable(drawable);
        commandBuffer->commit();
    }

    encoder = nullptr;
    commandBuffer = nullptr;
    drawable = nullptr;

    if (framePool) {
        framePool->release();
        framePool = nullptr;
    }
    hasFrameBegan = false;
}

int Renderer_Metal::getWidth() {
    return window ? window->getWidth() : 480;
}

int Renderer_Metal::getHeight() {
    return window ? window->getHeight() : 360;
}

float Renderer_Metal::getPixelDensity() {
    return window ? window->getPixelDensity() : 1.0f;
}

void Renderer_Metal::applyClip() {
    if (!encoder) return;

    if (!clipEnabled) {
        clipEmpty = false;
        encoder->setScissorRect(MTL::ScissorRect{0, 0, static_cast<NS::UInteger>(frameWidth), static_cast<NS::UInteger>(frameHeight)});
        return;
    }

    const int x0 = std::max(clipX, 0);
    const int y0 = std::max(clipY, 0);
    const int x1 = std::min(clipX + clipW, frameWidth);
    const int y1 = std::min(clipY + clipH, frameHeight);
    if (x1 <= x0 || y1 <= y0) {
        clipEmpty = true;
        return;
    }

    clipEmpty = false;
    encoder->setScissorRect(MTL::ScissorRect{static_cast<NS::UInteger>(x0), static_cast<NS::UInteger>(y0), static_cast<NS::UInteger>(x1 - x0), static_cast<NS::UInteger>(y1 - y0)});
}

void Renderer_Metal::setClip(int x, int y, int w, int h) {
    clipEnabled = true;
    clipX = x;
    clipY = y;
    clipW = w;
    clipH = h;
    applyClip();
}

void Renderer_Metal::clearClip() {
    clipEnabled = false;
    applyClip();
}

static void drawBlackBars(Renderer &renderer, int screenWidth, int screenHeight) {
    const float screenAspect = static_cast<float>(screenWidth) / screenHeight;
    const float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;

    if (screenAspect > projectAspect) {
        const float scale = static_cast<float>(screenHeight) / Scratch::projectHeight;
        const int barWidth = static_cast<int>(std::ceil((screenWidth - Scratch::projectWidth * scale) / 2.0f));
        renderer.drawBox(barWidth, screenHeight, barWidth / 2, screenHeight / 2, 0, 0, 0, 255);
        renderer.drawBox(barWidth, screenHeight, screenWidth - barWidth + barWidth / 2, screenHeight / 2, 0, 0, 0, 255);
    } else if (screenAspect < projectAspect) {
        const float scale = static_cast<float>(screenWidth) / Scratch::projectWidth;
        const int barHeight = static_cast<int>(std::ceil((screenHeight - Scratch::projectHeight * scale) / 2.0f));
        renderer.drawBox(screenWidth, barHeight, screenWidth / 2, barHeight / 2, 0, 0, 0, 255);
        renderer.drawBox(screenWidth, barHeight, screenWidth / 2, screenHeight - barHeight + barHeight / 2, 0, 0, 0, 255);
    }
}

void Renderer_Metal::renderSprites() {
    closePenPass();

    if (!hasFrameBegan) beginFrame(0, 255, 255, 255);
    else drawBox(getWidth(), getHeight(), getWidth() / 2, getHeight() / 2, 255, 255, 255, 255);

    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *currentSprite = *it;

        Image *image = currentSprite->currentCostumeImage;
        if (image) {
            const bool isSVG = currentSprite->costumes[currentSprite->currentCostume].isSVG;
            Render::calculateRenderPosition(currentSprite, isSVG);
            if (!currentSprite->visible) continue;

            ImageRenderParams params;
            params.centered = true;
            params.x = currentSprite->renderInfo.renderX;
            params.y = currentSprite->renderInfo.renderY;
            params.rotation = currentSprite->renderInfo.renderRotation;
            params.scale = currentSprite->renderInfo.renderScaleY;
            params.stretchX = std::abs(currentSprite->stretchX) * 0.01f;
            params.stretchY = std::abs(currentSprite->stretchY) * 0.01f;
            params.flip = (currentSprite->rotationStyle == currentSprite->LEFT_RIGHT && currentSprite->rotation < 0);
            params.opacity = 1.0f - std::clamp(currentSprite->ghostEffect, 0.0f, 100.0f) * 0.01f;
            params.brightness = currentSprite->brightnessEffect;
            params.colorEffect = currentSprite->colorEffect;
            params.fisheyeEffect = currentSprite->fisheyeEffect;
            params.whirlEffect = currentSprite->whirlEffect;
            params.pixelateEffect = currentSprite->pixelateEffect;
            params.mosaicEffect = currentSprite->mosaicEffect;

            image->render(params);
        }

        if (currentSprite->isStage) renderPenLayer();
    }

    if (speechManager) speechManager->render();

    drawBlackBars(*this, getWidth(), getHeight());
    MenuManager::render();
    Render::renderTouchControls();

    endFrame(true);
    lastPresentTime = std::chrono::steady_clock::now();
}

void Renderer_Metal::drawSolidTriangles(const SolidVertex *vertices, size_t count) {
    if (!encoder || clipEmpty || count == 0) return;

    encoder->setRenderPipelineState(solidPipeline);

    const size_t bytes = count * sizeof(SolidVertex);
    if (bytes <= kMaxInlineVertexBytes) {
        encoder->setVertexBytes(vertices, bytes, 0);
    } else {
        MTL::Buffer *buffer = device->newBuffer(vertices, bytes, MTL::ResourceStorageModeShared);
        encoder->setVertexBuffer(buffer, 0, 0);
        buffer->release();
    }

    const float viewSize[2] = {static_cast<float>(frameWidth), static_cast<float>(frameHeight)};
    encoder->setVertexBytes(viewSize, sizeof(viewSize), 1);
    encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(count));
}

void Renderer_Metal::drawSolidFan(const SolidVertex *vertices, size_t count) {
    if (count < 3) return;

    std::vector<SolidVertex> triangles;
    triangles.reserve((count - 2) * 3);
    for (size_t i = 1; i + 1 < count; ++i) {
        triangles.push_back(vertices[0]);
        triangles.push_back(vertices[i]);
        triangles.push_back(vertices[i + 1]);
    }
    drawSolidTriangles(triangles.data(), triangles.size());
}

void Renderer_Metal::drawTexturedQuad(MTL::Texture *texture, bool smooth, SpriteBlend blend, const TexturedVertex (&quad)[4], const SpriteParams &params) {
    if (!encoder || (clipEmpty && !penTargetActive) || !texture) return;

    MTL::RenderPipelineState *pipeline = spriteOpaquePipeline;
    if (penTargetActive) pipeline = penSpritePipeline;
    else if (blend == SpriteBlend::Alpha) pipeline = spriteBlendPipeline;
    else if (blend == SpriteBlend::Premultiplied) pipeline = spritePremultipliedPipeline;
    encoder->setRenderPipelineState(pipeline);

    const TexturedVertex triangles[6] = {quad[0], quad[1], quad[2], quad[0], quad[2], quad[3]};
    encoder->setVertexBytes(triangles, sizeof(triangles), 0);

    const float viewSize[2] = {static_cast<float>(frameWidth), static_cast<float>(frameHeight)};
    encoder->setVertexBytes(viewSize, sizeof(viewSize), 1);

    encoder->setFragmentBytes(&params, sizeof(params), 0);
    encoder->setFragmentTexture(texture, 0);
    encoder->setFragmentSamplerState(smooth ? linearSampler : nearestSampler, 0);
    encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6));
}

void Renderer_Metal::drawGlyphs(MTL::Texture *atlas, const TexturedVertex *triangles, size_t count, const float (&color)[4]) {
    if (!encoder || clipEmpty || !atlas || count == 0) return;

    encoder->setRenderPipelineState(textPipeline);

    const size_t bytes = count * sizeof(TexturedVertex);
    if (bytes <= kMaxInlineVertexBytes) {
        encoder->setVertexBytes(triangles, bytes, 0);
    } else {
        MTL::Buffer *buffer = device->newBuffer(triangles, bytes, MTL::ResourceStorageModeShared);
        encoder->setVertexBuffer(buffer, 0, 0);
        buffer->release();
    }

    const float viewSize[2] = {static_cast<float>(frameWidth), static_cast<float>(frameHeight)};
    encoder->setVertexBytes(viewSize, sizeof(viewSize), 1);
    encoder->setFragmentBytes(color, sizeof(color), 0);
    encoder->setFragmentTexture(atlas, 0);
    encoder->setFragmentSamplerState(linearSampler, 0);
    encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(count));
}

void Renderer_Metal::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    const float left = static_cast<float>(x - w / 2), top = static_cast<float>(y - h / 2);
    const float right = left + static_cast<float>(w), bottom = top + static_cast<float>(h);
    const float r = colorR / 255.0f, g = colorG / 255.0f, b = colorB / 255.0f, a = colorA / 255.0f;

    const SolidVertex quad[4] = {
        {left, top, r, g, b, a},
        {right, top, r, g, b, a},
        {right, bottom, r, g, b, a},
        {left, bottom, r, g, b, a}};
    drawSolidFan(quad, 4);
}

void Renderer_Metal::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    if (radii.isZero()) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
        return;
    }

    const auto outline = Render::roundedBoxOutline(w, h, x, y, radii);
    if (outline.size() < 3) return;

    const float r = colorR / 255.0f, g = colorG / 255.0f, b = colorB / 255.0f, a = colorA / 255.0f;
    std::vector<SolidVertex> vertices;
    vertices.reserve(outline.size());
    for (const auto &point : outline)
        vertices.push_back({point.x, point.y, r, g, b, a});
    drawSolidFan(vertices.data(), vertices.size());
}

void Renderer_Metal::setEdgeSmoothing(bool enabled) {
    edgeSmoothing = enabled;
}

void Renderer_Metal::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;

    const float radians = angleDeg * 3.14159265358979f / 180.0f;
    const float c = std::cos(radians), s = std::sin(radians);
    const float hw = w / 2.0f, hh = h / 2.0f;
    const float r = colorR / 255.0f, g = colorG / 255.0f, b = colorB / 255.0f, a = colorA / 255.0f;

    const float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    SolidVertex quad[4];
    for (int i = 0; i < 4; ++i) {
        quad[i] = {static_cast<float>(x) + corners[i][0] * c - corners[i][1] * s,
                   static_cast<float>(y) + corners[i][0] * s + corners[i][1] * c,
                   r, g, b, a};
    }
    drawSolidFan(quad, 4);
}

bool Renderer_Metal::appShouldRun() {
    if (OS::toExit) return false;
    if (!window) return false;

    auto *cocoaWindow = static_cast<WindowCocoa *>(window);
    bool throttle = Scratch::FPS > 0 && !Scratch::turbo && cocoaWindow->isVisible();
#ifdef ENABLE_MENU
    throttle = throttle && MenuManager::currentMenu == MenuId::Ingame;
#endif
    if (throttle) {
        using namespace std::chrono;
        const double wakeMs = Interpolation::msUntilWake();
        const auto due = lastPresentTime + microseconds(1000000 / Scratch::FPS);
        const double remaining = wakeMs >= 0.0 ? wakeMs / 1000.0 : duration<double>(due - steady_clock::now()).count();
        if (remaining > 0.002 && remaining < 1.0) cocoaWindow->waitForEvents(remaining - 0.001);
    }

    window->pollEvents();

    static int lastW = 0, lastH = 0;
    const int currentW = window->getWidth();
    const int currentH = window->getHeight();
    if (lastW != currentW || lastH != currentH) {
        lastW = currentW;
        lastH = currentH;
        if (Scratch::hqpen && penTexture) {
            destroyPenCanvas();
            createPenCanvas();
        }
    }

    return !window->shouldClose();
}
