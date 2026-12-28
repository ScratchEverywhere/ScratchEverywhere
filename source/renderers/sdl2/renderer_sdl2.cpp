#include "renderer_sdl2.hpp"
#include "image_sdl2.hpp"
#include "speech_manager_sdl2.hpp"
#include <cstring>
#include <penColorCache.hpp>
#include <window.hpp>

#include <algorithm>
#include <audio.hpp>
#include <cmath>
#include <image.hpp>
#include <input.hpp>
#include <log.hpp>
#include <menuManager.hpp>
#include <replay.hpp>
#include <runtime.hpp>
#include <string>
#include <text.hpp>
#include <types.hpp>
#include <unordered_map>
#include <vector>


#ifdef __WIIU__
#include <coreinit/debug.h>
#include <nn/act.h>
#include <whb/log_udp.h>
#include <whb/sdcard.h>
#endif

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

#ifdef __OGC__
#include <fat.h>
#include <ogc/system.h>
#endif

#ifdef GAMECUBE
#include <ogc/consol.h>
#include <ogc/exi.h>
#endif

static SDL_Texture *mainRenderTarget = nullptr;
static bool hasOverrideTarget = false;
static int overrideWidth = 0;
static int overrideHeight = 0;
SDL_Texture *penTexture = nullptr;
static SDL_Point penTextureSize = {640, 480};
static void penTextureChanged() { SDL_QueryTexture(penTexture, nullptr, nullptr, &penTextureSize.x, &penTextureSize.y); }

SpeechManagerSDL2 *speechManager = nullptr;

#if SDL_VERSION_ATLEAST(2, 0, 18)
#define SDL_HAS_GEOMETRY 1
static std::vector<SDL_Vertex> penVerts;

static SDL_Vertex *appendPenVerts(size_t count) {
    const size_t size = penVerts.size();
    if (penVerts.capacity() < size + count) penVerts.reserve(std::max<size_t>(4096, (size + count) * 2));
    penVerts.resize(size + count);
    return penVerts.data() + size;
}

static SDL_Vertex *writePenCircle(SDL_Vertex *out, float x, float y, double radius, unsigned int segments, const SDL_Color &color) {
    const auto &unit = Render::penCircleUnitTable(segments);
    SDL_Vertex previous = {{x + static_cast<float>(unit[0].first * radius), y + static_cast<float>(unit[0].second * radius)}, color, {0.0f, 0.0f}};
    for (unsigned int i = 0; i < segments; ++i) {
        const SDL_Vertex next = {{x + static_cast<float>(unit[i + 1].first * radius), y + static_cast<float>(unit[i + 1].second * radius)}, color, {0.0f, 0.0f}};
        *out++ = {{x, y}, color, {0.0f, 0.0f}};
        *out++ = previous;
        *out++ = next;
        previous = next;
    }
    return out;
}

static struct {
    bool valid = false;
    float x = 0, y = 0;
    double radius = 0;
    SDL_Color color = {0, 0, 0, 0};
} lastPenCap;

static constexpr size_t kPenVertsFlushThreshold = 60000 * 6;

static void flushPenVertsIfLarge(SDL_Renderer *renderer) {
    if (penVerts.size() < kPenVertsFlushThreshold || penTexture == nullptr) return;
    Replay::DrawScope drawTime;
    SDL_Texture *previous = SDL_GetRenderTarget(renderer);
    SDL_SetRenderTarget(renderer, penTexture);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer, nullptr, penVerts.data(), static_cast<int>(penVerts.size()), nullptr, 0);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    penVerts.clear();
    SDL_SetRenderTarget(renderer, previous);
}
#else
#define SDL_HAS_GEOMETRY 0
#endif

static PenColorCache penColorCache;
static double penColorScale = 1.0;
static int penColorTexW = 0;
static int penColorTexH = 0;

void drawBlackBars(SDL_Renderer *renderer, int screenWidth, int screenHeight) {
    float screenAspect = static_cast<float>(screenWidth) / screenHeight;
    float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;

    if (screenAspect > projectAspect) {
        // Vertical bars,,,
        float scale = static_cast<float>(screenHeight) / Scratch::projectHeight;
        float scaledProjectWidth = Scratch::projectWidth * scale;
        float barWidth = (screenWidth - scaledProjectWidth) / 2.0f;

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_Rect leftBar = {0, 0, static_cast<int>(std::ceil(barWidth)), screenHeight};
        SDL_Rect rightBar = {static_cast<int>(std::floor(screenWidth - barWidth)), 0, static_cast<int>(std::ceil(barWidth)), screenHeight};

        SDL_RenderFillRect(renderer, &leftBar);
        SDL_RenderFillRect(renderer, &rightBar);
    } else if (screenAspect < projectAspect) {
        // Horizontal bars,,,
        float scale = static_cast<float>(screenWidth) / Scratch::projectWidth;
        float scaledProjectHeight = Scratch::projectHeight * scale;
        float barHeight = (screenHeight - scaledProjectHeight) / 2.0f;

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_Rect topBar = {0, 0, screenWidth, static_cast<int>(std::ceil(barHeight))};
        SDL_Rect bottomBar = {0, static_cast<int>(std::floor(screenHeight - barHeight)), screenWidth, static_cast<int>(std::ceil(barHeight))};

        SDL_RenderFillRect(renderer, &topBar);
        SDL_RenderFillRect(renderer, &bottomBar);
    }
}

Renderer_SDL2::Renderer_SDL2() {
#ifdef __WIIU__
    int windowWidth = 854;
    int windowHeight = 480;
#elif defined(__SWITCH__)
    int windowWidth = 1280;
    int windowHeight = 720;
#elif defined(__OGC__)
    int windowWidth = 640;
    int windowHeight = 480;
#elif defined(VITA)
    int windowWidth = 960;
    int windowHeight = 544;
#elif defined(__PSP__)
    int windowWidth = 480;
    int windowHeight = 272;
#elif defined(__PS4__)
    int windowWidth = 1280;
    int windowHeight = 720;
#elif defined(__UT1604__)
    int windowWidth = 1080;
    int windowHeight = 1920;

#elif defined(WEBOS)
    // SDL has to be initialized before window creation on webOS
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) < 0) {
        error = "Failed to initialize SDL2: " + std::string(SDL_GetError());
        return;
    }

    int windowWidth = 800;
    int windowHeight = 480;

    SDL_DisplayMode mode;
    SDL_GetDisplayMode(0, 0, &mode);
    if (mode.w > 0 && mode.h > 0) {
        windowWidth = mode.w;
        windowHeight = mode.h;
    }
#else
    int windowWidth = 480;
    int windowHeight = 360;
#endif

    window = createWindow(windowWidth, windowHeight, "Scratch Everywhere!", WindowingBackends::SDL2);
    if (window->error.has_value()) {
        error = "Failed to init window: " + window->error.value();
        delete window;
        window = nullptr;
        return;
    }
    Sdlrenderer = SDL_CreateRenderer((SDL_Window *)window->getHandle(), -1, SDL_RENDERER_ACCELERATED);
    if (Sdlrenderer == nullptr) {
        error = "Could not create renderer: " + std::string(SDL_GetError());
        return;
    }
#ifdef VITA
    OS::captureTexturePool();
#endif
}

Renderer_SDL2::~Renderer_SDL2() {
    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }

    if (penTexture != nullptr) SDL_DestroyTexture(penTexture);

    TextObject::cleanupText();
    SDL_DestroyRenderer(Sdlrenderer);

    if (window) {
        window->cleanup();
        delete window;
        window = nullptr;
    }

    SDL_Quit();
}

void Renderer_SDL2::setRenderTarget(void *renderTarget, int width, int height) {
    mainRenderTarget = static_cast<SDL_Texture *>(renderTarget);
    overrideWidth = width;
    overrideHeight = height;
    hasOverrideTarget = true;
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
}

void Renderer_SDL2::clearRenderTarget() {
    mainRenderTarget = nullptr;
    hasOverrideTarget = false;
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
}

bool Renderer_SDL2::createSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerSDL2();
    return speechManager != nullptr;
}

void Renderer_SDL2::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

SpeechManager *Renderer_SDL2::getSpeechManager() {
    return speechManager;
}

int Renderer_SDL2::getWidth() {
    if (hasOverrideTarget) return overrideWidth;
    if (window) return window->getWidth();
    return 480;
}

int Renderer_SDL2::getHeight() {
    if (hasOverrideTarget) return overrideHeight;
    if (window) return window->getHeight();
    return 360;
}

float Renderer_SDL2::getPixelDensity() {
    if (window) return window->getPixelDensity();
    return 1.0f;
}

bool Renderer_SDL2::initPen() {
    if (penTexture != nullptr) return true;

    if (Scratch::hqpen) {
        if (Scratch::projectWidth / static_cast<double>(getWidth()) < Scratch::projectHeight / static_cast<double>(getHeight()))
            penTexture = SDL_CreateTexture(Sdlrenderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, Scratch::projectWidth * (getHeight() / static_cast<double>(Scratch::projectHeight)), getHeight());
        else
            penTexture = SDL_CreateTexture(Sdlrenderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, getWidth(), Scratch::projectHeight * (getWidth() / static_cast<double>(Scratch::projectWidth)));
    } else penTexture = SDL_CreateTexture(Sdlrenderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, Scratch::projectWidth, Scratch::projectHeight);

    penTextureChanged();
    penColorCache.invalidate();
    lastPenCap.valid = false;
    // Clear the texture
    SDL_SetTextureBlendMode(penTexture, SDL_BLENDMODE_BLEND);
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 0, 0);
    SDL_RenderClear(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
    return true;
}

#if SDL_HAS_GEOMETRY
void Renderer_SDL2::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = (100.0 - sprite->penData.color.transparency) / 100.0 * 255.0;

    const int penWidth = penTextureSize.x, penHeight = penTextureSize.y;

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx1 = static_cast<float>(x1 * scale + penWidth / 2.0);
    const float sy1 = static_cast<float>(-y1 * scale + penHeight / 2.0);
    const float sx2 = static_cast<float>(x2 * scale + penWidth / 2.0);
    const float sy2 = static_cast<float>(-y2 * scale + penHeight / 2.0);

    const double dx = sx2 - sx1;
    const double dy = sy2 - sy1;

    const double length = sqrt(dx * dx + dy * dy);
    const double drawWidth = (sprite->penData.size / 2.0f) * scale;

    if (length <= 0) return;

    const float nx = static_cast<float>((-dy / length) * drawWidth);
    const float ny = static_cast<float>((dx / length) * drawWidth);

    const SDL_Color sdlColor = {
        static_cast<Uint8>(rgbColor.r),
        static_cast<Uint8>(rgbColor.g),
        static_cast<Uint8>(rgbColor.b),
        static_cast<Uint8>(alpha)};

    const SDL_Vertex v0 = {{sx1 + nx, sy1 + ny}, sdlColor, {0.0f, 0.0f}}; // top left
    const SDL_Vertex v1 = {{sx1 - nx, sy1 - ny}, sdlColor, {0.0f, 0.0f}}; // bottom left
    const SDL_Vertex v2 = {{sx2 + nx, sy2 + ny}, sdlColor, {0.0f, 0.0f}}; // top right
    const SDL_Vertex v3 = {{sx2 - nx, sy2 - ny}, sdlColor, {0.0f, 0.0f}}; // bottom right

    lastPenCap.valid = false;
    penColorCache.drew(std::min(sx1, sx2) - drawWidth, std::min(sy1, sy2) - drawWidth, std::max(sx1, sx2) + drawWidth, std::max(sy1, sy2) + drawWidth);
    // squarey
    penVerts.push_back(v0);
    penVerts.push_back(v1);
    penVerts.push_back(v2);

    penVerts.push_back(v1);
    penVerts.push_back(v3);
    penVerts.push_back(v2);
#if SDL_HAS_GEOMETRY
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL2::penDotFast(Sprite *sprite) {
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = (100.0 - sprite->penData.color.transparency) / 100.0 * 255.0;

    const int penWidth = penTextureSize.x, penHeight = penTextureSize.y;

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx = static_cast<float>(sprite->xPosition * scale + penWidth / 2.0);
    const float sy = static_cast<float>(-sprite->yPosition * scale + penHeight / 2.0);

    const float halfSize = static_cast<float>((sprite->penData.size / 2.0f) * scale);

    const SDL_Color sdlColor = {
        static_cast<Uint8>(rgbColor.r),
        static_cast<Uint8>(rgbColor.g),
        static_cast<Uint8>(rgbColor.b),
        alpha};

    const SDL_Vertex v0 = {{sx - halfSize, sy - halfSize}, sdlColor, {0.0f, 0.0f}}; // top left
    const SDL_Vertex v1 = {{sx - halfSize, sy + halfSize}, sdlColor, {0.0f, 0.0f}}; // bottom left
    const SDL_Vertex v2 = {{sx + halfSize, sy - halfSize}, sdlColor, {0.0f, 0.0f}}; // top right
    const SDL_Vertex v3 = {{sx + halfSize, sy + halfSize}, sdlColor, {0.0f, 0.0f}}; // bottom right

    lastPenCap.valid = false;
    penColorCache.drew(sx - halfSize, sy - halfSize, sx + halfSize, sy + halfSize);
    // squarey
    penVerts.push_back(v0);
    penVerts.push_back(v1);
    penVerts.push_back(v2);

    penVerts.push_back(v1);
    penVerts.push_back(v3);
    penVerts.push_back(v2);
#if SDL_HAS_GEOMETRY
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL2::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = (100.0 - sprite->penData.color.transparency) / 100.0 * 255.0;

    const int penWidth = penTextureSize.x, penHeight = penTextureSize.y;

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx1 = static_cast<float>((x1 + penOffset) * scale + penWidth / 2.0);
    const float sy1 = static_cast<float>(-(y1 + penOffset) * scale + penHeight / 2.0);
    const float sx2 = static_cast<float>((x2 + penOffset) * scale + penWidth / 2.0);
    const float sy2 = static_cast<float>(-(y2 + penOffset) * scale + penHeight / 2.0);

    const double dx = sx2 - sx1;
    const double dy = sy2 - sy1;

    const double length = sqrt(dx * dx + dy * dy);
    const double drawWidth = (sprite->penData.size / 2.0f) * scale;

    const SDL_Color sdlColor = {
        static_cast<uint8_t>(rgbColor.r),
        static_cast<uint8_t>(rgbColor.g),
        static_cast<uint8_t>(rgbColor.b),
        static_cast<uint8_t>(alpha)};

    penColorCache.drew(std::min(sx1, sx2) - drawWidth, std::min(sy1, sy2) - drawWidth, std::max(sx1, sx2) + drawWidth, std::max(sy1, sy2) + drawWidth);

    const unsigned int circleSegments = Render::penCapSegments(drawWidth, 8.0, sprite->penData.size);
    const bool startDrawn = lastPenCap.valid && lastPenCap.x == sx1 && lastPenCap.y == sy1 && lastPenCap.radius == drawWidth &&
                            std::memcmp(&lastPenCap.color, &sdlColor, sizeof sdlColor) == 0;
    SDL_Vertex *out = appendPenVerts((length > 0 ? 6 : 0) + (startDrawn ? 3 : 6) * static_cast<size_t>(circleSegments));

    if (length > 0) {
        const float nx = static_cast<float>((-dy / length) * drawWidth);
        const float ny = static_cast<float>((dx / length) * drawWidth);

        const SDL_Vertex v0 = {{sx1 + nx, sy1 + ny}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v1 = {{sx1 - nx, sy1 - ny}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v2 = {{sx2 + nx, sy2 + ny}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v3 = {{sx2 - nx, sy2 - ny}, sdlColor, {0.0f, 0.0f}};

        *out++ = v0;
        *out++ = v1;
        *out++ = v2;

        *out++ = v1;
        *out++ = v3;
        *out++ = v2;
    }

    if (!startDrawn) out = writePenCircle(out, sx1, sy1, drawWidth, circleSegments, sdlColor);
    writePenCircle(out, sx2, sy2, drawWidth, circleSegments, sdlColor);
    lastPenCap.valid = sdlColor.a == 255;
    lastPenCap.x = sx2;
    lastPenCap.y = sy2;
    lastPenCap.radius = drawWidth;
    lastPenCap.color = sdlColor;
#if SDL_HAS_GEOMETRY
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL2::penDotAccurate(Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = static_cast<Uint8>((100.0 - sprite->penData.color.transparency) / 100.0 * 255.0);

    const int penWidth = penTextureSize.x, penHeight = penTextureSize.y;

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx = static_cast<float>((sprite->xPosition + penOffset) * scale + penWidth / 2.0);
    const float sy = static_cast<float>(-(sprite->yPosition + penOffset) * scale + penHeight / 2.0);

    const float radius = static_cast<float>((sprite->penData.size / 2.0f) * scale);

    const SDL_Color sdlColor = {
        static_cast<uint8_t>(rgbColor.r),
        static_cast<uint8_t>(rgbColor.g),
        static_cast<uint8_t>(rgbColor.b),
        static_cast<uint8_t>(alpha)};

    penColorCache.drew(sx - radius, sy - radius, sx + radius, sy + radius);

    const unsigned int circleSegments = Render::penCapSegments(radius, 16.0, sprite->penData.size);
    writePenCircle(appendPenVerts(3 * static_cast<size_t>(circleSegments)), sx, sy, radius, circleSegments, sdlColor);
    lastPenCap.valid = false;
#if SDL_HAS_GEOMETRY
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL2::penStamp(Sprite *sprite) {
    Image *image = sprite->currentCostumeImage;
    if (!image) return;

    const Costume &costume = sprite->costumes[sprite->currentCostume];

    SDL_SetRenderTarget(Sdlrenderer, penTexture);

    // clear line draw queue so stamp can be rendered on top
    if (!penVerts.empty()) {
        SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_BLEND);
        {
            Replay::DrawScope drawTime;
            SDL_RenderGeometry(Sdlrenderer, nullptr, penVerts.data(), penVerts.size(), nullptr, 0);
        }
        SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_NONE);
        penVerts.clear();
    }

    const bool isSVG = costume.isSVG;
    Render::calculateRenderPosition(sprite, isSVG);

    // Pen mapping stuff
    const auto &cords = Scratch::screenToScratchCoords(sprite->renderInfo.renderX, sprite->renderInfo.renderY, getWidth(), getHeight());
    float penX = cords.first + Scratch::projectWidth / 2.0f;
    float penY = -cords.second + Scratch::projectHeight / 2.0f;

    float penScale;
    if (Scratch::hqpen) {
        int penWidth;
        int penHeight;
        SDL_QueryTexture(penTexture, nullptr, nullptr, &penWidth, &penHeight);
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
    params.flip = (sprite->rotationStyle == sprite->LEFT_RIGHT && sprite->rotation < 0);
    params.opacity = 1.0f - (std::clamp(sprite->ghostEffect, 0.0, 100.0) * 0.01f);
    params.brightness = sprite->brightnessEffect;

    image->render(params);
    penColorCache.invalidate();
    lastPenCap.valid = false;

    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
}

void Renderer_SDL2::penClear() {
    if (!penTexture || penTexture == nullptr) return;
    penColorCache.invalidate();
    lastPenCap.valid = false;
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 0, 0);
    SDL_RenderClear(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
    if (!penVerts.empty()) penVerts.clear();
}
#else
void Render::penMoveFast(double, double, double, double, Sprite *) {} // stub pen for SDL2 versions that don't support the geometry API
void Render::penDotFast(Sprite *) {}
void Render::penMoveAccurate(double, double, double, double, Sprite *) {}
void Render::penDotAccurate(Sprite *) {}
void Render::penStamp(Sprite *) {}
void Render::penClear() {}
#endif

void Renderer_SDL2::cleanupPen() {
    if (penTexture != nullptr) {
        SDL_DestroyTexture(penTexture);
        penTexture = nullptr;
    }
    penColorCache.release();
    penVerts.clear();
    penVerts.shrink_to_fit();
}

size_t Renderer_SDL2::penColorBytes() const { return penColorCache.bytes(); }
void Renderer_SDL2::releasePenColor() { penColorCache.release(); }

void Renderer_SDL2::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    if (penTexture == nullptr) return;

    penColorTexW = penTextureSize.x;
    penColorTexH = penTextureSize.y;
    penColorScale = penColorTexH / static_cast<double>(Scratch::projectHeight);

    const int x0 = std::clamp(static_cast<int>(std::floor(minX * penColorScale + penColorTexW / 2.0)) - 1, 0, penColorTexW);
    const int y0 = std::clamp(static_cast<int>(std::floor(-maxY * penColorScale + penColorTexH / 2.0)) - 1, 0, penColorTexH);
    const int x1 = std::clamp(static_cast<int>(std::ceil(maxX * penColorScale + penColorTexW / 2.0)) + 2, 0, penColorTexW);
    const int y1 = std::clamp(static_cast<int>(std::ceil(-minY * penColorScale + penColorTexH / 2.0)) + 2, 0, penColorTexH);

    penColorCache.require(penColorTexW, penColorTexH, x0, y0, x1, y1, [this](const PenColorCache::Rect &area, uint8_t *pixels) {
        SDL_Texture *previous = SDL_GetRenderTarget(Sdlrenderer);
        SDL_SetRenderTarget(Sdlrenderer, penTexture);
#if SDL_HAS_GEOMETRY
        if (!penVerts.empty()) {
            SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_BLEND);
            {
                Replay::DrawScope drawTime;
                SDL_RenderGeometry(Sdlrenderer, nullptr, penVerts.data(), penVerts.size(), nullptr, 0);
            }
            SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_NONE);
            penVerts.clear();
        }
#endif
        const SDL_Rect rect = {area.x, area.y, area.w, area.h};
        const bool ok = SDL_RenderReadPixels(Sdlrenderer, &rect, SDL_PIXELFORMAT_RGBA32, pixels, area.w * 4) == 0;
        SDL_SetRenderTarget(Sdlrenderer, previous);
        return ok;
    });
}

bool Renderer_SDL2::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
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

void Renderer_SDL2::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (!hasFrameBegan) {
        SDL_SetRenderDrawColor(Sdlrenderer, colorR, colorG, colorB, 255);
        SDL_RenderClear(Sdlrenderer);
        hasFrameBegan = true;
    }
}

void Renderer_SDL2::endFrame(bool shouldFlush) {
    SDL_RenderPresent(Sdlrenderer);
    hasFrameBegan = false;
}

namespace {
struct SolidBlendScope {
    SDL_Renderer *renderer;
    bool active;
    SolidBlendScope(SDL_Renderer *r, uint8_t alpha) : renderer(r), active(alpha < 255) {
        if (active) SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    }
    ~SolidBlendScope() {
        if (active) SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    }
};
} // namespace

void Renderer_SDL2::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    SolidBlendScope blend(Sdlrenderer, colorA);
    SDL_SetRenderDrawColor(Sdlrenderer, colorR, colorG, colorB, colorA);
    SDL_Rect rect = {x - (w / 2), y - (h / 2), w, h};
    SDL_RenderFillRect(Sdlrenderer, &rect);
}

void Renderer_SDL2::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    SolidBlendScope blend(Sdlrenderer, colorA);
    const float rad = angleDeg * 3.14159265358979f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = w / 2.0f, hh = h / 2.0f;
    const float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    float px[4], py[4];
    for (int i = 0; i < 4; ++i) {
        px[i] = (float)x + corners[i][0] * c - corners[i][1] * s;
        py[i] = (float)y + corners[i][0] * s + corners[i][1] * c;
    }
    const SDL_Color col = {colorR, colorG, colorB, colorA};
    SDL_Vertex verts[4];
    for (int i = 0; i < 4; ++i)
        verts[i] = {{px[i], py[i]}, col, {0.0f, 0.0f}};
    const int indices[6] = {0, 1, 2, 2, 3, 0};
    SDL_RenderGeometry(Sdlrenderer, nullptr, verts, 4, indices, 6);
}

void Renderer_SDL2::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    if (radii.isZero()) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
        return;
    }

    const auto outline = Render::roundedBoxOutline(w, h, x, y, radii);
    if (outline.size() < 3) return;

    SolidBlendScope blend(Sdlrenderer, colorA);
    const SDL_Color col = {colorR, colorG, colorB, colorA};
    std::vector<SDL_Vertex> verts;
    verts.reserve((outline.size() - 2) * 3);
    for (size_t i = 1; i + 1 < outline.size(); ++i) {
        verts.push_back({{outline[0].x, outline[0].y}, col, {0.0f, 0.0f}});
        verts.push_back({{outline[i].x, outline[i].y}, col, {0.0f, 0.0f}});
        verts.push_back({{outline[i + 1].x, outline[i + 1].y}, col, {0.0f, 0.0f}});
    }

    SDL_RenderGeometry(Sdlrenderer, nullptr, verts.data(), static_cast<int>(verts.size()), nullptr, 0);
}

void Renderer_SDL2::setClip(int x, int y, int w, int h) {
    SDL_Rect clipRect = {
        x,
        y,
        std::max(0, w),
        std::max(0, h)};
    SDL_RenderSetClipRect(Sdlrenderer, &clipRect);
}

void Renderer_SDL2::clearClip() {
    SDL_RenderSetClipRect(Sdlrenderer, nullptr);
}

void Renderer_SDL2::renderSprites() {
    SDL_SetRenderDrawColor(Sdlrenderer, 255, 255, 255, 255);
    SDL_RenderClear(Sdlrenderer);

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
            params.opacity = 1.0f - (std::clamp(currentSprite->ghostEffect, 0.0, 100.0) * 0.01f);
            params.brightness = currentSprite->brightnessEffect;

            image->render(params);
        }
        // Draw collision points (for debugging)
        // std::vector<std::pair<double, double>> collisionPoints = Scratch::getCollisionPoints(currentSprite);
        // SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 0, 255); // Black points

        // for (const auto &point : collisionPoints) {
        //     double screenX = (point.first * Render::renderScale) + (getWidth() / 2);
        //     double screenY = (point.second * -Render::renderScale) + (getHeight() / 2);

        //     SDL_Rect debugPointRect;
        //     debugPointRect.x = static_cast<int>(screenX - Render::renderScale); // center it a bit
        //     debugPointRect.y = static_cast<int>(screenY - Render::renderScale);
        //     debugPointRect.w = static_cast<int>(2 * Render::renderScale);
        //     debugPointRect.h = static_cast<int>(2 * Render::renderScale);

        //     SDL_RenderFillRect(Sdlrenderer, &debugPointRect);
        // }

        if (currentSprite->isStage) renderPenLayer();
    }

    if (speechManager) {
        speechManager->render();
    }

    drawBlackBars(Sdlrenderer, getWidth(), getHeight());
    MenuManager::render();
    Render::renderTouchControls();

    SDL_RenderPresent(Sdlrenderer);
}

void Renderer_SDL2::renderPenLayer() {
#if SDL_HAS_GEOMETRY
    if (!penVerts.empty()) {
        SDL_SetRenderTarget(Sdlrenderer, penTexture);
        SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_BLEND);

        {
            Replay::DrawScope drawTime;
            SDL_RenderGeometry(Sdlrenderer, nullptr, penVerts.data(), penVerts.size(), nullptr, 0);
        }
        penVerts.clear();

        SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
        SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_NONE);
    }

    SDL_Rect renderRect = {0, 0, 0, 0};

    if (static_cast<float>(getWidth()) / getHeight() > static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight) {
        renderRect.x = std::ceil((getWidth() - Scratch::projectWidth * (static_cast<float>(getHeight()) / Scratch::projectHeight)) / 2.0f);
        renderRect.w = getWidth() - renderRect.x * 2;
        renderRect.h = getHeight();
    } else {
        renderRect.y = std::ceil((getHeight() - Scratch::projectHeight * (static_cast<float>(getWidth()) / Scratch::projectWidth)) / 2.0f);
        renderRect.h = getHeight() - renderRect.y * 2;
        renderRect.w = getWidth();
    }

#if SDL_VERSION_ATLEAST(2, 0, 12)
    int penTextureWidth = 0;
    SDL_QueryTexture(penTexture, nullptr, nullptr, &penTextureWidth, nullptr);
    SDL_SetTextureScaleMode(penTexture, renderRect.w < penTextureWidth ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
#endif
    SDL_RenderCopy(Sdlrenderer, penTexture, nullptr, &renderRect);
#endif
}

bool Renderer_SDL2::appShouldRun() {
    if (OS::toExit) return false;
    if (window) {
        window->pollEvents();

        static int lastW = 0, lastH = 0;
        int currentW = getWidth();
        int currentH = getHeight();

        if (lastW != currentW || lastH != currentH) {
            lastW = currentW;
            lastH = currentH;

            if (Scratch::hqpen) {
                SDL_Texture *newTexture;
                if (Scratch::projectWidth / static_cast<double>(currentW) < Scratch::projectHeight / static_cast<double>(currentH))
                    newTexture = SDL_CreateTexture(Sdlrenderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, Scratch::projectWidth * (currentH / static_cast<double>(Scratch::projectHeight)), currentH);
                else
                    newTexture = SDL_CreateTexture(Sdlrenderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, currentW, Scratch::projectHeight * (currentW / static_cast<double>(Scratch::projectWidth)));

                SDL_SetTextureBlendMode(newTexture, SDL_BLENDMODE_NONE);
                SDL_SetTextureBlendMode(penTexture, SDL_BLENDMODE_NONE);
                SDL_SetRenderTarget(Sdlrenderer, newTexture);
                SDL_RenderCopy(Sdlrenderer, penTexture, nullptr, nullptr);
                SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
                SDL_SetTextureBlendMode(newTexture, SDL_BLENDMODE_BLEND);
                SDL_DestroyTexture(penTexture);
                penTexture = newTexture;
                penTextureChanged();
                penColorCache.invalidate();
                lastPenCap.valid = false;
            }
        }

        return !window->shouldClose();
    }
    return false;
}
