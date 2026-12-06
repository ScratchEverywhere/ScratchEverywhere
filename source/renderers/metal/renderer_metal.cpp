#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

#include "renderer_metal.hpp"
#include "speech_manager_metal.hpp"
#include "text.hpp"
#include "window.hpp"
#include <log.hpp>
#include <windowing/cocoa/window_cocoa.hpp>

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
    layer->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
    layer->setFramebufferOnly(true);

    pool->release();
}

Renderer_Metal::~Renderer_Metal() {
    if (hasFrameBegan) endFrame(false);

    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }

    TextObject::cleanupText();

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
    return true;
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

void Renderer_Metal::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (hasFrameBegan || !layer) return;
    hasFrameBegan = true;

    framePool = NS::AutoreleasePool::alloc()->init();

    if (window->getWidth() <= 0 || window->getHeight() <= 0) return;

    drawable = layer->nextDrawable();
    if (!drawable) return;

    MTL::RenderPassDescriptor *pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    MTL::RenderPassColorAttachmentDescriptor *color = pass->colorAttachments()->object(0);
    color->setTexture(drawable->texture());
    color->setLoadAction(MTL::LoadActionClear);
    color->setStoreAction(MTL::StoreActionStore);
    color->setClearColor(MTL::ClearColor::Make(colorR / 255.0, colorG / 255.0, colorB / 255.0, 1.0));

    commandBuffer = queue->commandBuffer();
    encoder = commandBuffer->renderCommandEncoder(pass);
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

void Renderer_Metal::setClip(int x, int y, int w, int h) {
}

void Renderer_Metal::clearClip() {
}

void Renderer_Metal::renderSprites() {
}

void Renderer_Metal::renderPenLayer() {
}

void Renderer_Metal::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
}

void Renderer_Metal::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
}

bool Renderer_Metal::appShouldRun() {
    if (!window) return false;
    window->pollEvents();
    return !window->shouldClose();
}

void Renderer_Metal::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
}

void Renderer_Metal::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
}

void Renderer_Metal::penDotFast(Sprite *sprite) {
}

void Renderer_Metal::penDotAccurate(Sprite *sprite) {
}

void Renderer_Metal::penStamp(Sprite *sprite) {
}

void Renderer_Metal::penClear() {
}
