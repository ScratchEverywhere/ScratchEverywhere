#include "renderer_sdl3.hpp"
#include "SDL3/SDL_oldnames.h"
#include "batch_sdl3.hpp"
#include "menuManager.hpp"
#include "speech_manager_sdl3.hpp"
#include "window_sdl3.hpp"
#include <menuManager.hpp>
#include <window.hpp>

#include <algorithm>
#include <audio.hpp>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <downloader.hpp>
#include <image.hpp>
#include <image_sdl3.hpp>
#include <input.hpp>
#include <log.hpp>
#include <math.hpp>
#include <penColorCache.hpp>
#include <replay.hpp>
#include <runtime.hpp>
#include <string>
#include <text.hpp>
#include <types.hpp>
#include <unordered_map>
#include <vector>

#ifdef __SWITCH__
#include <switch.h>

char nickname[0x21];
#endif

#ifdef VITA
#include <psp2/io/fcntl.h>
#include <psp2/net/http.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/touch.h>
#endif

#ifdef __XBOX__
#include <os.hpp>
#endif

static SDL_Texture *mainRenderTarget = nullptr;
static bool hasOverrideTarget = false;
static int overrideWidth = 0;
static int overrideHeight = 0;
SDL_Texture *penTexture = nullptr;

static PenColorCache penColorCache;
static double penColorScale = 1.0;
static float penColorTexW = 0;
static float penColorTexH = 0;

static inline SDL_FColor toFColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
}

static inline SDL_Vertex flatVertex(float x, float y, const SDL_FColor &c) {
    return {{x, y}, c, {0.0f, 0.0f}};
}

static inline void penTriangle(const SDL_Vertex &a, const SDL_Vertex &b, const SDL_Vertex &c) {
    SDL3Batch::addTriangle(nullptr, SDL_BLENDMODE_BLEND, a, b, c);
}

void drawBlackBars(SDL_Renderer *renderer, int screenWidth, int screenHeight) {
    (void)renderer;
    const float screenAspect = static_cast<float>(screenWidth) / screenHeight;
    const float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;
    const SDL_FColor black = {0.0f, 0.0f, 0.0f, 1.0f};

    if (screenAspect > projectAspect) {
        const float scale = static_cast<float>(screenHeight) / Scratch::projectHeight;
        const float barWidth = (screenWidth - Scratch::projectWidth * scale) / 2.0f;
        SDL3Batch::addFilledRect({0, 0, std::ceil(barWidth), static_cast<float>(screenHeight)}, black, SDL_BLENDMODE_NONE);
        SDL3Batch::addFilledRect({std::floor(screenWidth - barWidth), 0, std::ceil(barWidth), static_cast<float>(screenHeight)}, black, SDL_BLENDMODE_NONE);
    } else if (screenAspect < projectAspect) {
        const float scale = static_cast<float>(screenWidth) / Scratch::projectWidth;
        const float barHeight = (screenHeight - Scratch::projectHeight * scale) / 2.0f;
        SDL3Batch::addFilledRect({0, 0, static_cast<float>(screenWidth), std::ceil(barHeight)}, black, SDL_BLENDMODE_NONE);
        SDL3Batch::addFilledRect({0, std::floor(screenHeight - barHeight), static_cast<float>(screenWidth), std::ceil(barHeight)}, black, SDL_BLENDMODE_NONE);
    }
}

Renderer_SDL3::Renderer_SDL3() {
#ifdef __SWITCH__
    int windowWidth = 1280;
    int windowHeight = 720;
#elif defined(VITA)
    int windowWidth = 960;
    int windowHeight = 544;
#elif defined(__XBOX__)
    int windowWidth = 640;
    int windowHeight = 480;
#else
    int windowWidth = 480;
    int windowHeight = 360;
#endif

    window = createWindow(windowWidth, windowHeight, "Scratch Everywhere!", WindowingBackends::SDL3);
    if (window->error.has_value()) {
        error = "Failed to init window: " + window->error.value();
        delete window;
        window = nullptr;
        return;
    }
    Sdlrenderer = SDL_CreateRenderer((SDL_Window *)window->getHandle(), "");
    if (Sdlrenderer == nullptr) {
        error = "Could not create renderer: " + std::string(SDL_GetError());
        return;
    }
    SDL3Batch::init(Sdlrenderer);
}

Renderer_SDL3::~Renderer_SDL3() {
    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }
    if (penTexture != nullptr) {
        SDL3Batch::textureDestroyed(penTexture);
        SDL_DestroyTexture(penTexture);
        penTexture = nullptr;
    }

    TextObject::cleanupText();
    SDL3Batch::shutdown();
    SDL_DestroyRenderer(Sdlrenderer);

    if (window) {
        window->cleanup();
        delete window;
        window = nullptr;
    }

    SDL_Quit();
}

void Renderer_SDL3::setRenderTarget(void *renderTarget, int width, int height) {
    mainRenderTarget = static_cast<SDL_Texture *>(renderTarget);
    overrideWidth = width;
    overrideHeight = height;
    hasOverrideTarget = true;
    SDL3Batch::setTarget(mainRenderTarget);
    SDL3Batch::bindTarget();
}

void Renderer_SDL3::clearRenderTarget() {
    mainRenderTarget = nullptr;
    hasOverrideTarget = false;
    SDL3Batch::setTarget(mainRenderTarget);
    SDL3Batch::bindTarget();
}

bool Renderer_SDL3::createSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerSDL3();
    return speechManager != nullptr;
}

void Renderer_SDL3::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

SpeechManager *Renderer_SDL3::getSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerSDL3();
    return speechManager;
}

int Renderer_SDL3::getWidth() {
    if (hasOverrideTarget) return overrideWidth;
    if (window) return window->getWidth();
    return 480;
}

int Renderer_SDL3::getHeight() {
    if (hasOverrideTarget) return overrideHeight;
    if (window) return window->getHeight();
    return 360;
}

float Renderer_SDL3::getPixelDensity() {
    if (window) return window->getPixelDensity();
    return 1.0f;
}

bool Renderer_SDL3::initPen() {
    if (penTexture != nullptr) return true;

    constexpr auto penFormat = SDL_PIXELFORMAT_RGBA8888;

    if (Scratch::hqpen) {
        if (Scratch::projectWidth / static_cast<double>(getWidth()) < Scratch::projectHeight / static_cast<double>(getHeight()))
            penTexture = SDL_CreateTexture(Sdlrenderer, penFormat, SDL_TEXTUREACCESS_TARGET, Scratch::projectWidth * (getHeight() / static_cast<double>(Scratch::projectHeight)), getHeight());
        else
            penTexture = SDL_CreateTexture(Sdlrenderer, penFormat, SDL_TEXTUREACCESS_TARGET, getWidth(), Scratch::projectHeight * (getWidth() / static_cast<double>(Scratch::projectWidth)));
    } else penTexture = SDL_CreateTexture(Sdlrenderer, penFormat, SDL_TEXTUREACCESS_TARGET, Scratch::projectWidth, Scratch::projectHeight);

    if (!penTexture) return false;
    penColorCache.invalidate();

    SDL_SetTextureBlendMode(penTexture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(penTexture, SDL_SCALEMODE_NEAREST);
    SDL3Batch::clear(penTexture, 0, 0, 0, 0);
    SDL3Batch::bindTarget();

    return true;
}

void Renderer_SDL3::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    if (!penTexture) return;
    SDL3Batch::setTarget(penTexture);

    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - sprite->penData.color.transparency) / 100.0f;

    float penWidth = 640.0f;
    float penHeight = 480.0f;
    SDL_GetTextureSize(penTexture, &penWidth, &penHeight);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx1 = static_cast<float>((x1 + penOffset) * scale + penWidth / 2.0);
    const float sy1 = static_cast<float>(-(y1 + penOffset) * scale + penHeight / 2.0);
    const float sx2 = static_cast<float>((x2 + penOffset) * scale + penWidth / 2.0);
    const float sy2 = static_cast<float>(-(y2 + penOffset) * scale + penHeight / 2.0);

    const double dx = sx2 - sx1;
    const double dy = sy2 - sy1;

    const double length = sqrt(dx * dx + dy * dy);
    const double drawWidth = (sprite->penData.size / 2.0f) * scale;
    penColorCache.drew(std::min(sx1, sx2) - drawWidth, std::min(sy1, sy2) - drawWidth, std::max(sx1, sx2) + drawWidth, std::max(sy1, sy2) + drawWidth);

    const SDL_FColor c = {rgbColor.r / 255.0f, rgbColor.g / 255.0f, rgbColor.b / 255.0f, alpha};

    if (length > 0) {
        const float nx = static_cast<float>((-dy / length) * drawWidth);
        const float ny = static_cast<float>((dx / length) * drawWidth);

        const SDL_Vertex v0 = flatVertex(sx1 + nx, sy1 + ny, c);
        const SDL_Vertex v1 = flatVertex(sx1 - nx, sy1 - ny, c);
        const SDL_Vertex v2 = flatVertex(sx2 + nx, sy2 + ny, c);
        const SDL_Vertex v3 = flatVertex(sx2 - nx, sy2 - ny, c);

        penTriangle(v0, v1, v2);
        penTriangle(v1, v3, v2);
    }

    const unsigned int circleSegments = Render::penCapSegments(drawWidth, 8.0, sprite->penData.size);
    const auto &unit = Render::penCircleUnitTable(circleSegments);

    const SDL_Vertex c1 = flatVertex(sx1, sy1, c);
    const SDL_Vertex c2 = flatVertex(sx2, sy2, c);
    for (unsigned int i = 0; i < circleSegments; ++i) {
        const float ax = static_cast<float>(unit[i].first * drawWidth);
        const float ay = static_cast<float>(unit[i].second * drawWidth);
        const float bx = static_cast<float>(unit[i + 1].first * drawWidth);
        const float by = static_cast<float>(unit[i + 1].second * drawWidth);

        penTriangle(c1, flatVertex(sx1 + ax, sy1 + ay, c), flatVertex(sx1 + bx, sy1 + by, c));
        penTriangle(c2, flatVertex(sx2 + ax, sy2 + ay, c), flatVertex(sx2 + bx, sy2 + by, c));
    }
}

void Renderer_SDL3::penDotAccurate(Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    if (!penTexture) return;
    SDL3Batch::setTarget(penTexture);

    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - sprite->penData.color.transparency) / 100.0f;

    float penWidth = 640.0f;
    float penHeight = 480.0f;
    SDL_GetTextureSize(penTexture, &penWidth, &penHeight);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx = static_cast<float>((sprite->xPosition + penOffset) * scale + penWidth / 2.0);
    const float sy = static_cast<float>(-(sprite->yPosition + penOffset) * scale + penHeight / 2.0);
    const float radius = static_cast<float>((sprite->penData.size / 2.0f) * scale);
    penColorCache.drew(sx - radius, sy - radius, sx + radius, sy + radius);

    const SDL_FColor c = {rgbColor.r / 255.0f, rgbColor.g / 255.0f, rgbColor.b / 255.0f, alpha};

    const unsigned int circleSegments = Render::penCapSegments(radius, 16.0, sprite->penData.size);
    const auto &unit = Render::penCircleUnitTable(circleSegments);

    const SDL_Vertex center = flatVertex(sx, sy, c);
    for (unsigned int i = 0; i < circleSegments; ++i) {
        penTriangle(center,
                    flatVertex(sx + static_cast<float>(unit[i].first * radius), sy + static_cast<float>(unit[i].second * radius), c),
                    flatVertex(sx + static_cast<float>(unit[i + 1].first * radius), sy + static_cast<float>(unit[i + 1].second * radius), c));
    }
}

void Renderer_SDL3::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    if (!penTexture) return;
    SDL3Batch::setTarget(penTexture);

    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - sprite->penData.color.transparency) / 100.0f;

    float penWidth = 640;
    float penHeight = 480;
    SDL_GetTextureSize(penTexture, &penWidth, &penHeight);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx1 = static_cast<float>(x1 * scale + penWidth / 2.0);
    const float sy1 = static_cast<float>(-y1 * scale + penHeight / 2.0);
    const float sx2 = static_cast<float>(x2 * scale + penWidth / 2.0);
    const float sy2 = static_cast<float>(-y2 * scale + penHeight / 2.0);

    const double dx = sx2 - sx1;
    const double dy = sy2 - sy1;

    const double length = sqrt(dx * dx + dy * dy);
    const double drawWidth = (sprite->penData.size / 2.0f) * scale;
    penColorCache.drew(std::min(sx1, sx2) - drawWidth, std::min(sy1, sy2) - drawWidth, std::max(sx1, sx2) + drawWidth, std::max(sy1, sy2) + drawWidth);

    if (length <= 0) return;

    const float nx = static_cast<float>((-dy / length) * drawWidth);
    const float ny = static_cast<float>((dx / length) * drawWidth);

    const SDL_FColor c = {rgbColor.r / 255.0f, rgbColor.g / 255.0f, rgbColor.b / 255.0f, alpha};

    const SDL_Vertex v0 = flatVertex(sx1 + nx, sy1 + ny, c); // top left
    const SDL_Vertex v1 = flatVertex(sx1 - nx, sy1 - ny, c); // bottom left
    const SDL_Vertex v2 = flatVertex(sx2 + nx, sy2 + ny, c); // top right
    const SDL_Vertex v3 = flatVertex(sx2 - nx, sy2 - ny, c); // bottom right

    penTriangle(v0, v1, v2);
    penTriangle(v1, v3, v2);
}

void Renderer_SDL3::penDotFast(Sprite *sprite) {
    if (!penTexture) return;
    SDL3Batch::setTarget(penTexture);

    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - sprite->penData.color.transparency) / 100.0f;

    float penWidth = 640;
    float penHeight = 480;
    SDL_GetTextureSize(penTexture, &penWidth, &penHeight);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx = static_cast<float>(sprite->xPosition * scale + penWidth / 2.0);
    const float sy = static_cast<float>(-sprite->yPosition * scale + penHeight / 2.0);
    const float halfSize = static_cast<float>((sprite->penData.size / 2.0f) * scale);
    penColorCache.drew(sx - halfSize, sy - halfSize, sx + halfSize, sy + halfSize);

    const SDL_FColor c = {rgbColor.r / 255.0f, rgbColor.g / 255.0f, rgbColor.b / 255.0f, alpha};
    SDL3Batch::addFilledRect({sx - halfSize, sy - halfSize, halfSize * 2.0f, halfSize * 2.0f}, c);
}

void Renderer_SDL3::penStamp(Sprite *sprite) {
    if (!penTexture) return;
    Image *image = sprite->currentCostumeImage;
    if (!image) return;

    const Costume &costume = sprite->costumes[sprite->currentCostume];

    SDL3Batch::setTarget(penTexture);

    const bool isSVG = costume.isSVG;
    Render::calculateRenderPosition(sprite, isSVG);

    // Pen mapping stuff
    const auto &cords = Scratch::screenToScratchCoords(sprite->renderInfo.renderX, sprite->renderInfo.renderY, getWidth(), getHeight());
    float penX = cords.first + Scratch::projectWidth / 2.0f;
    float penY = -cords.second + Scratch::projectHeight / 2.0f;

    float penScale;
    if (Scratch::hqpen) {
        float penWidth;
        float penHeight;
        SDL_GetTextureSize(penTexture, &penWidth, &penHeight);
        const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

        penX *= scale;
        penY *= scale;
        penScale = sprite->renderInfo.renderScaleY;
    } else {
        penScale = (sprite->size / 100.0f) / costume.bitmapResolution;
    }

    ImageRenderParams params;
    params.centered = true;
    params.x = penX;
    params.y = penY;
    params.rotation = sprite->renderInfo.renderRotation;
    params.scale = penScale;
    params.stretchX = std::abs(sprite->stretchX) * 0.01f;
    params.stretchY = std::abs(sprite->stretchY) * 0.01f;
    params.flip = (sprite->rotationStyle == sprite->LEFT_RIGHT && sprite->rotation < 0);
    params.opacity = 1.0f - (std::clamp(sprite->ghostEffect, 0.0, 100.0) * 0.01f);
    params.brightness = sprite->brightnessEffect;

    image->render(params);
    penColorCache.invalidate();
}

void Renderer_SDL3::penClear() {
    if (!penTexture) return;
    penColorCache.invalidate();
    SDL3Batch::clear(penTexture, 0, 0, 0, 0);
    SDL3Batch::bindTarget();
}

void Renderer_SDL3::cleanupPen() {
    penColorCache.release();
    if (penTexture != nullptr) {
        SDL3Batch::textureDestroyed(penTexture);
        SDL_DestroyTexture(penTexture);
        penTexture = nullptr;
    }
}

size_t Renderer_SDL3::penColorBytes() const { return penColorCache.bytes(); }
void Renderer_SDL3::releasePenColor() { penColorCache.release(); }

void Renderer_SDL3::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    if (penTexture == nullptr) return;

    SDL_GetTextureSize(penTexture, &penColorTexW, &penColorTexH);
    penColorScale = penColorTexH / static_cast<double>(Scratch::projectHeight);

    const int w = static_cast<int>(penColorTexW);
    const int h = static_cast<int>(penColorTexH);
    const int x0 = std::clamp(static_cast<int>(std::floor(minX * penColorScale + penColorTexW / 2.0)) - 1, 0, w);
    const int y0 = std::clamp(static_cast<int>(std::floor(-maxY * penColorScale + penColorTexH / 2.0)) - 1, 0, h);
    const int x1 = std::clamp(static_cast<int>(std::ceil(maxX * penColorScale + penColorTexW / 2.0)) + 2, 0, w);
    const int y1 = std::clamp(static_cast<int>(std::ceil(-minY * penColorScale + penColorTexH / 2.0)) + 2, 0, h);

    penColorCache.require(w, h, x0, y0, x1, y1, [this](const PenColorCache::Rect &area, uint8_t *pixels) {
        SDL3Batch::flush();
        SDL_Texture *previous = SDL_GetRenderTarget(Sdlrenderer);
        SDL_SetRenderTarget(Sdlrenderer, penTexture);
        const SDL_Rect rect = {area.x, area.y, area.w, area.h};
        SDL_Surface *read = SDL_RenderReadPixels(Sdlrenderer, &rect);
        SDL_SetRenderTarget(Sdlrenderer, previous);
        if (read == nullptr) return false;
        SDL_Surface *surface = SDL_ConvertSurface(read, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(read);
        if (surface == nullptr) return false;
        const bool whole = surface->w == area.w && surface->h == area.h;
        for (int y = 0; whole && y < area.h; y++)
            std::memcpy(pixels + static_cast<size_t>(y) * area.w * 4, static_cast<const uint8_t *>(surface->pixels) + static_cast<size_t>(y) * surface->pitch, static_cast<size_t>(area.w) * 4);
        SDL_DestroySurface(surface);
        return whole;
    });
}

bool Renderer_SDL3::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    const int px = static_cast<int>(std::floor(x * penColorScale + penColorTexW / 2.0));
    const int py = static_cast<int>(std::floor(-y * penColorScale + penColorTexH / 2.0));
    const uint8_t *pixel = penColorCache.pixel(px, py);
    if (pixel == nullptr) return false;
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    a = pixel[3];
    return a != 0;
}

void Renderer_SDL3::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (!hasFrameBegan) {
        SDL3Batch::setTarget(mainRenderTarget);
        SDL3Batch::clear(mainRenderTarget, colorR, colorG, colorB, 255);
        hasFrameBegan = true;
    }
}

void Renderer_SDL3::endFrame(bool shouldFlush) {
    SDL3Batch::setTarget(mainRenderTarget);
    SDL3Batch::bindTarget();
    SDL_RenderPresent(Sdlrenderer);
    hasFrameBegan = false;
}

void Renderer_SDL3::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    SDL3Batch::addFilledRect({x - (w / 2.0f), y - (h / 2.0f), static_cast<float>(w), static_cast<float>(h)},
                             toFColor(colorR, colorG, colorB, colorA));
}

void Renderer_SDL3::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    const float rad = angleDeg * 3.14159265358979f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = w / 2.0f, hh = h / 2.0f;
    const float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    SDL_FPoint pos[4];
    for (int i = 0; i < 4; ++i) {
        pos[i].x = (float)x + corners[i][0] * c - corners[i][1] * s;
        pos[i].y = (float)y + corners[i][0] * s + corners[i][1] * c;
    }
    const SDL_FPoint uv[4] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
    SDL3Batch::addQuad(nullptr, SDL_BLENDMODE_BLEND, pos, uv, toFColor(colorR, colorG, colorB, colorA));
}

void Renderer_SDL3::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    if (radii.isZero()) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
        return;
    }

    const auto outline = Render::roundedBoxOutline(w, h, x, y, radii);
    if (outline.size() < 3) return;

    const SDL_FColor col = toFColor(colorR, colorG, colorB, colorA);
    const SDL_Vertex origin = flatVertex(outline[0].x, outline[0].y, col);
    for (size_t i = 1; i + 1 < outline.size(); ++i) {
        SDL3Batch::addTriangle(nullptr, SDL_BLENDMODE_BLEND, origin,
                               flatVertex(outline[i].x, outline[i].y, col),
                               flatVertex(outline[i + 1].x, outline[i + 1].y, col));
    }
}

void Renderer_SDL3::setClip(int x, int y, int w, int h) {
    SDL3Batch::bindTarget();
    SDL_Rect r = {x, y, w, h};
    SDL_SetRenderClipRect(Sdlrenderer, &r);
}

void Renderer_SDL3::clearClip() {
    SDL3Batch::bindTarget();
    SDL_SetRenderClipRect(Sdlrenderer, nullptr);
}

void Renderer_SDL3::renderSprites() {
    SDL3Batch::setTarget(mainRenderTarget);
    SDL3Batch::clear(mainRenderTarget, 255, 255, 255, 255);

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
            params.hasRotationTrig = true;
            params.rotCos = currentSprite->renderInfo.rotCos;
            params.rotSin = currentSprite->renderInfo.rotSin;
            params.scale = currentSprite->renderInfo.renderScaleY;
            params.stretchX = std::abs(currentSprite->stretchX) * 0.01f;
            params.stretchY = std::abs(currentSprite->stretchY) * 0.01f;
            params.flip = (currentSprite->rotationStyle == currentSprite->LEFT_RIGHT && currentSprite->rotation < 0);
            params.opacity = 1.0f - (std::clamp(currentSprite->ghostEffect, 0.0, 100.0) * 0.01f);
            params.brightness = currentSprite->brightnessEffect;

            image->render(params);
        }

        if (currentSprite->isStage) renderPenLayer();
    }

    if (speechManager) {
        speechManager->render();
    }

    drawBlackBars(Sdlrenderer, getWidth(), getHeight());
    MenuManager::render();
    Render::renderTouchControls();

    SDL3Batch::bindTarget();
    SDL_RenderPresent(Sdlrenderer);
}

void Renderer_SDL3::renderPenLayer() {
    if (!penTexture) return;

    SDL3Batch::setTarget(mainRenderTarget);

    SDL_FRect renderRect = {0, 0, 0, 0};
    if (static_cast<float>(getWidth()) / getHeight() > static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight) {
        renderRect.x = std::ceil((getWidth() - Scratch::projectWidth * (static_cast<float>(getHeight()) / Scratch::projectHeight)) / 2.0f);
        renderRect.w = getWidth() - renderRect.x * 2;
        renderRect.h = getHeight();
    } else {
        renderRect.y = std::ceil((getHeight() - Scratch::projectHeight * (static_cast<float>(getWidth()) / Scratch::projectWidth)) / 2.0f);
        renderRect.h = getHeight() - renderRect.y * 2;
        renderRect.w = getWidth();
    }

    float penTextureWidth = 0.0f, penTextureHeight = 0.0f;
    SDL_GetTextureSize(penTexture, &penTextureWidth, &penTextureHeight);
    SDL_SetTextureScaleMode(penTexture, renderRect.w < penTextureWidth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    SDL3Batch::addRect(penTexture, SDL_BLENDMODE_BLEND, renderRect, {0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
}

bool Renderer_SDL3::appShouldRun() {
    if (OS::toExit) return false;
    if (window) {
        window->pollEvents();

        static int lastW = 0, lastH = 0;
        int currentW = getWidth();
        int currentH = getHeight();

        if (lastW != currentW || lastH != currentH) {
            lastW = currentW;
            lastH = currentH;

            if (Scratch::hqpen && penTexture) {
                // Recreate pen texture
                SDL3Batch::textureDestroyed(penTexture);
                SDL_DestroyTexture(penTexture);
                penTexture = nullptr;
                initPen();
            }
        }

        return !window->shouldClose();
    }
    return false;
}
