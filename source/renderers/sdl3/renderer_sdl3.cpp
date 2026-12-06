#include "renderer_sdl3.hpp"
#include "SDL3/SDL_oldnames.h"
#include "menuManager.hpp"
#include "speech_manager_sdl3.hpp"
#include "window_sdl3.hpp"
#include <menuManager.hpp>
#include <window.hpp>

#include <algorithm>
#include <audio.hpp>
#include <cmath>
#include <cstdlib>
#include <downloader.hpp>
#include <image.hpp>
#include <image_sdl3.hpp>
#include <input.hpp>
#include <log.hpp>
#include <math.hpp>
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

static std::vector<SDL_Vertex> penVerts;

static constexpr size_t kPenVertsFlushThreshold = 60000 * 6;

static SDL_Surface *penColorSurface = nullptr;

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
static SDL_Rect penColorRect = {0, 0, 0, 0};
static double penColorScale = 1.0;
static float penColorTexW = 0;
static float penColorTexH = 0;

void drawBlackBars(SDL_Renderer *renderer, int screenWidth, int screenHeight) {
    float screenAspect = static_cast<float>(screenWidth) / screenHeight;
    float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;

    if (screenAspect > projectAspect) {
        // Vertical bars
        float scale = static_cast<float>(screenHeight) / Scratch::projectHeight;
        float scaledProjectWidth = Scratch::projectWidth * scale;
        float barWidth = (screenWidth - scaledProjectWidth) / 2.0f;

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_FRect leftBar = {0, 0, std::ceil(barWidth), static_cast<float>(screenHeight)};
        SDL_FRect rightBar = {std::floor(screenWidth - barWidth), 0, std::ceil(barWidth), static_cast<float>(screenHeight)};

        SDL_RenderFillRect(renderer, &leftBar);
        SDL_RenderFillRect(renderer, &rightBar);
    } else if (screenAspect < projectAspect) {
        // Horizontal bars
        float scale = static_cast<float>(screenWidth) / Scratch::projectWidth;
        float scaledProjectHeight = Scratch::projectHeight * scale;
        float barHeight = (screenHeight - scaledProjectHeight) / 2.0f;

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_FRect topBar = {0, 0, static_cast<float>(screenWidth), std::ceil(barHeight)};
        SDL_FRect bottomBar = {0, std::floor(screenHeight - barHeight), static_cast<float>(screenWidth), std::ceil(barHeight)};

        SDL_RenderFillRect(renderer, &topBar);
        SDL_RenderFillRect(renderer, &bottomBar);
    }
}

Renderer_SDL3::Renderer_SDL3() {
#ifdef __SWITCH__
    int windowWidth = 1280;
    int windowHeight = 720;
#elif defined(VITA)
    int windowWidth = 960;
    int windowHeight = 544;
#elif defined(__PS2__)
     int windowWidth = 640;
     int windowHeight = 448;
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
}

Renderer_SDL3::~Renderer_SDL3() {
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

void Renderer_SDL3::setRenderTarget(void *renderTarget, int width, int height) {
    mainRenderTarget = static_cast<SDL_Texture *>(renderTarget);
    overrideWidth = width;
    overrideHeight = height;
    hasOverrideTarget = true;
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
}

void Renderer_SDL3::clearRenderTarget() {
    mainRenderTarget = nullptr;
    hasOverrideTarget = false;
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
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
#ifdef __PS2__
    Log::logWarning("Pen is not currently supported on PS2");
    return false;
#endif
#ifndef __PS2__
    if (penTexture != nullptr) return true;

    constexpr auto penFormat = SDL_PIXELFORMAT_RGBA8888;

    if (Scratch::hqpen) {
        if (Scratch::projectWidth / static_cast<double>(getWidth()) < Scratch::projectHeight / static_cast<double>(getHeight()))
            penTexture = SDL_CreateTexture(Sdlrenderer, penFormat, SDL_TEXTUREACCESS_TARGET, Scratch::projectWidth * (getHeight() / static_cast<double>(Scratch::projectHeight)), getHeight());
        else
            penTexture = SDL_CreateTexture(Sdlrenderer, penFormat, SDL_TEXTUREACCESS_TARGET, getWidth(), Scratch::projectHeight * (getWidth() / static_cast<double>(Scratch::projectWidth)));
    } else penTexture = SDL_CreateTexture(Sdlrenderer, penFormat, SDL_TEXTUREACCESS_TARGET, Scratch::projectWidth, Scratch::projectHeight);

    // Clear the texture
    SDL_SetTextureBlendMode(penTexture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(penTexture, SDL_SCALEMODE_NEAREST);
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 0, 0);
    SDL_RenderClear(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);

    return true;
#endif
}

void Renderer_SDL3::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
#ifndef __PS2__
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - sprite->penData.color.transparency) / 100.0f;

    float penWidth = 640.0f;
    float penHeight = 480.0f;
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

    const SDL_FColor sdlColor = {
        rgbColor.r / 255.0f,
        rgbColor.g / 255.0f,
        rgbColor.b / 255.0f,
        alpha};

    if (length > 0) {
        const float nx = static_cast<float>((-dy / length) * drawWidth);
        const float ny = static_cast<float>((dx / length) * drawWidth);

        const SDL_Vertex v0 = {{sx1 + nx, sy1 + ny}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v1 = {{sx1 - nx, sy1 - ny}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v2 = {{sx2 + nx, sy2 + ny}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v3 = {{sx2 - nx, sy2 - ny}, sdlColor, {0.0f, 0.0f}};

        penVerts.push_back(v0);
        penVerts.push_back(v1);
        penVerts.push_back(v2);

        penVerts.push_back(v1);
        penVerts.push_back(v3);
        penVerts.push_back(v2);
    }

    const unsigned int circleSegments = std::max(8.0, 8.0f * (sprite->penData.size / 150.0f));
    const auto &unit = Render::penCircleUnitTable(circleSegments);

    for (unsigned int i = 0; i < circleSegments; ++i) {
        float x1_c = sx1 + static_cast<float>(unit[i].first * drawWidth);
        float y1_c = sy1 + static_cast<float>(unit[i].second * drawWidth);
        float x2_c = sx1 + static_cast<float>(unit[i + 1].first * drawWidth);
        float y2_c = sy1 + static_cast<float>(unit[i + 1].second * drawWidth);

        const SDL_Vertex cv0 = {{sx1, sy1}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex cv1 = {{x1_c, y1_c}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex cv2 = {{x2_c, y2_c}, sdlColor, {0.0f, 0.0f}};

        penVerts.push_back(cv0);
        penVerts.push_back(cv1);
        penVerts.push_back(cv2);

        x1_c = sx2 + static_cast<float>(unit[i].first * drawWidth);
        y1_c = sy2 + static_cast<float>(unit[i].second * drawWidth);
        x2_c = sx2 + static_cast<float>(unit[i + 1].first * drawWidth);
        y2_c = sy2 + static_cast<float>(unit[i + 1].second * drawWidth);

        const SDL_Vertex cv3 = {{sx2, sy2}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex cv4 = {{x1_c, y1_c}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex cv5 = {{x2_c, y2_c}, sdlColor, {0.0f, 0.0f}};

        penVerts.push_back(cv3);
        penVerts.push_back(cv4);
        penVerts.push_back(cv5);
    }
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL3::penDotAccurate(Sprite *sprite) {
#ifndef __PS2__
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const float alpha = (100.0f - sprite->penData.color.transparency) / 100.0f;

    float penWidth = 640.0f;
    float penHeight = 480.0f;
    SDL_GetTextureSize(penTexture, &penWidth, &penHeight);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx = static_cast<float>(sprite->xPosition * scale + penWidth / 2.0);
    const float sy = static_cast<float>(-sprite->yPosition * scale + penHeight / 2.0);

    const float radius = static_cast<float>((sprite->penData.size / 2.0f) * scale);

    const SDL_FColor sdlColor = {
        rgbColor.r / 255.0f,
        rgbColor.g / 255.0f,
        rgbColor.b / 255.0f,
        alpha};

    const unsigned int circleSegments = std::max(16.0, 16.0f * (sprite->penData.size / 150.0f));
    const auto &unit = Render::penCircleUnitTable(circleSegments);

    for (unsigned int i = 0; i < circleSegments; ++i) {
        const float x1 = sx + static_cast<float>(unit[i].first * radius);
        const float y1 = sy + static_cast<float>(unit[i].second * radius);
        const float x2 = sx + static_cast<float>(unit[i + 1].first * radius);
        const float y2 = sy + static_cast<float>(unit[i + 1].second * radius);

        const SDL_Vertex v0 = {{sx, sy}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v1 = {{x1, y1}, sdlColor, {0.0f, 0.0f}};
        const SDL_Vertex v2 = {{x2, y2}, sdlColor, {0.0f, 0.0f}};

        penVerts.push_back(v0);
        penVerts.push_back(v1);
        penVerts.push_back(v2);
    }
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL3::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
#ifndef __PS2__
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    float alpha = (100.0 - sprite->penData.color.transparency) / 100.0;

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

    if (length <= 0) return;

    const float nx = static_cast<float>((-dy / length) * drawWidth);
    const float ny = static_cast<float>((dx / length) * drawWidth);

    const SDL_FColor sdlColor = {
        static_cast<float>(rgbColor.r / 255.0f),
        static_cast<float>(rgbColor.g / 255.0f),
        static_cast<float>(rgbColor.b / 255.0f),
        static_cast<float>(alpha)};

    const SDL_Vertex v0 = {{sx1 + nx, sy1 + ny}, sdlColor, {0.0f, 0.0f}}; // top left
    const SDL_Vertex v1 = {{sx1 - nx, sy1 - ny}, sdlColor, {0.0f, 0.0f}}; // bottom left
    const SDL_Vertex v2 = {{sx2 + nx, sy2 + ny}, sdlColor, {0.0f, 0.0f}}; // top right
    const SDL_Vertex v3 = {{sx2 - nx, sy2 - ny}, sdlColor, {0.0f, 0.0f}}; // bottom right

    // squarey
    penVerts.push_back(v0);
    penVerts.push_back(v1);
    penVerts.push_back(v2);

    penVerts.push_back(v1);
    penVerts.push_back(v3);
    penVerts.push_back(v2);
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL3::penDotFast(Sprite *sprite) {
#ifndef __PS2__
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    float alpha = (100.0 - sprite->penData.color.transparency) / 100.0;

    float penWidth = 640;
    float penHeight = 480;
    SDL_GetTextureSize(penTexture, &penWidth, &penHeight);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx = static_cast<float>(sprite->xPosition * scale + penWidth / 2.0);
    const float sy = static_cast<float>(-sprite->yPosition * scale + penHeight / 2.0);

    const float halfSize = static_cast<float>((sprite->penData.size / 2.0f) * scale);

    const SDL_FColor sdlColor = {
        static_cast<float>(rgbColor.r / 255.0f),
        static_cast<float>(rgbColor.g / 255.0f),
        static_cast<float>(rgbColor.b / 255.0f),
        alpha};

    const SDL_Vertex v0 = {{sx - halfSize, sy - halfSize}, sdlColor, {0.0f, 0.0f}}; // top left
    const SDL_Vertex v1 = {{sx - halfSize, sy + halfSize}, sdlColor, {0.0f, 0.0f}}; // bottom left
    const SDL_Vertex v2 = {{sx + halfSize, sy - halfSize}, sdlColor, {0.0f, 0.0f}}; // top right
    const SDL_Vertex v3 = {{sx + halfSize, sy + halfSize}, sdlColor, {0.0f, 0.0f}}; // bottom right

    // squarey
    penVerts.push_back(v0);
    penVerts.push_back(v1);
    penVerts.push_back(v2);

    penVerts.push_back(v1);
    penVerts.push_back(v3);
    penVerts.push_back(v2);
    flushPenVertsIfLarge(Sdlrenderer);
#endif
}

void Renderer_SDL3::penStamp(Sprite *sprite) {
#ifndef __PS2__
    auto imgFind = Scratch::costumeImages.find(sprite->costumes[sprite->currentCostume].fullName);
    if (imgFind == Scratch::costumeImages.end()) {
        Log::logWarning("Invalid Image for Stamp");
        return;
    }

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

    Image_SDL3 *image = reinterpret_cast<Image_SDL3 *>(imgFind->second.get());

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
        SDL_GetTextureSize(image->texture, &penWidth, &penHeight);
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
    params.opacity = 1.0f - (std::clamp(sprite->ghostEffect, 0.0f, 100.0f) * 0.01f);
    params.brightness = sprite->brightnessEffect;

    image->render(params);

    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
#endif
}

void Renderer_SDL3::penClear() {
#ifndef __PS2__
    if (!penTexture || penTexture == nullptr) return;
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 0, 0);
    SDL_RenderClear(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
    penVerts.clear();
#endif
}

void Renderer_SDL3::cleanupPen() {
    #ifndef __PS2__
    SDL_DestroySurface(penColorSurface);
    penColorSurface = nullptr;
    if (penTexture != nullptr) {
        SDL_DestroyTexture(penTexture);
        penTexture = nullptr;
    }
    penVerts.clear();
    penVerts.shrink_to_fit();
    #endif
}

void Renderer_SDL3::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    #ifndef __PS2__
    SDL_DestroySurface(penColorSurface);
    penColorSurface = nullptr;
    if (penTexture == nullptr) return;

    SDL_GetTextureSize(penTexture, &penColorTexW, &penColorTexH);
    penColorScale = penColorTexH / static_cast<double>(Scratch::projectHeight);

    const int w = static_cast<int>(penColorTexW);
    const int h = static_cast<int>(penColorTexH);
    const int x0 = std::clamp(static_cast<int>(std::floor(minX * penColorScale + penColorTexW / 2.0)) - 1, 0, w);
    const int y0 = std::clamp(static_cast<int>(std::floor(-maxY * penColorScale + penColorTexH / 2.0)) - 1, 0, h);
    const int x1 = std::clamp(static_cast<int>(std::ceil(maxX * penColorScale + penColorTexW / 2.0)) + 2, 0, w);
    const int y1 = std::clamp(static_cast<int>(std::ceil(-minY * penColorScale + penColorTexH / 2.0)) + 2, 0, h);
    if (x1 <= x0 || y1 <= y0) return;
    penColorRect = {x0, y0, x1 - x0, y1 - y0};

    SDL_Texture *previous = SDL_GetRenderTarget(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    if (!penVerts.empty()) {
        SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_BLEND);
        {
            Replay::DrawScope drawTime;
            SDL_RenderGeometry(Sdlrenderer, nullptr, penVerts.data(), penVerts.size(), nullptr, 0);
        }
        SDL_SetRenderDrawBlendMode(Sdlrenderer, SDL_BLENDMODE_NONE);
        penVerts.clear();
    }
    penColorSurface = SDL_RenderReadPixels(Sdlrenderer, &penColorRect);
    SDL_SetRenderTarget(Sdlrenderer, previous);
    #endif
}

bool Renderer_SDL3::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    #ifndef __PS2__
    if (penColorSurface == nullptr) return false;
    const int px = static_cast<int>(std::floor(x * penColorScale + penColorTexW / 2.0)) - penColorRect.x;
    const int py = static_cast<int>(std::floor(-y * penColorScale + penColorTexH / 2.0)) - penColorRect.y;
    if (px < 0 || py < 0 || px >= penColorRect.w || py >= penColorRect.h) return false;
    return SDL_ReadSurfacePixel(penColorSurface, px, py, &r, &g, &b, &a) && a != 0;
    #endif
}

void Renderer_SDL3::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (!hasFrameBegan) {
        SDL_SetRenderDrawColor(Sdlrenderer, colorR, colorG, colorB, 255);
        SDL_RenderClear(Sdlrenderer);
        hasFrameBegan = true;
    }
}

void Renderer_SDL3::endFrame(bool shouldFlush) {
    SDL_RenderPresent(Sdlrenderer);
    SDL_Delay(16);
    hasFrameBegan = false;
}

void Renderer_SDL3::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    SDL_SetRenderDrawColor(Sdlrenderer, colorR, colorG, colorB, colorA);
    SDL_FRect rect = {x - (w / 2.0f), y - (h / 2.0f), static_cast<float>(w), static_cast<float>(h)};
    SDL_RenderFillRect(Sdlrenderer, &rect);
}

void Renderer_SDL3::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    const float rad = angleDeg * 3.14159265358979f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = w / 2.0f, hh = h / 2.0f;
    const float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    float px[4], py[4];
    for (int i = 0; i < 4; ++i) {
        px[i] = (float)x + corners[i][0] * c - corners[i][1] * s;
        py[i] = (float)y + corners[i][0] * s + corners[i][1] * c;
    }
    const SDL_FColor col = {colorR / 255.0f, colorG / 255.0f, colorB / 255.0f, colorA / 255.0f};
    SDL_Vertex verts[4];
    for (int i = 0; i < 4; ++i) verts[i] = {{px[i], py[i]}, col, {0.0f, 0.0f}};
    const int indices[6] = {0, 1, 2, 2, 3, 0};
    SDL_RenderGeometry(Sdlrenderer, nullptr, verts, 4, indices, 6);
}

void Renderer_SDL3::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    if (radii.isZero()) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
        return;
    }

    const auto outline = Render::roundedBoxOutline(w, h, x, y, radii);
    if (outline.size() < 3) return;

    const SDL_FColor col = {colorR / 255.0f, colorG / 255.0f, colorB / 255.0f, colorA / 255.0f};
    std::vector<SDL_Vertex> verts;
    verts.reserve((outline.size() - 2) * 3);
    for (size_t i = 1; i + 1 < outline.size(); ++i) {
        verts.push_back({{outline[0].x, outline[0].y}, col, {0.0f, 0.0f}});
        verts.push_back({{outline[i].x, outline[i].y}, col, {0.0f, 0.0f}});
        verts.push_back({{outline[i + 1].x, outline[i + 1].y}, col, {0.0f, 0.0f}});
    }

    SDL_RenderGeometry(Sdlrenderer, nullptr, verts.data(), static_cast<int>(verts.size()), nullptr, 0);
}

void Renderer_SDL3::setClip(int x, int y, int w, int h) {
    SDL_Rect r = {x, y, w, h};
    SDL_SetRenderClipRect(Sdlrenderer, &r);
}

void Renderer_SDL3::clearClip() {
    SDL_SetRenderClipRect(Sdlrenderer, nullptr);
}

void Renderer_SDL3::renderSprites() {
    SDL_SetRenderDrawColor(Sdlrenderer, 255, 255, 255, 255);
    SDL_RenderClear(Sdlrenderer);

    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *currentSprite = *it;
        auto imgFind = Scratch::costumeImages.find(currentSprite->costumes[currentSprite->currentCostume].fullName);
        if (imgFind != Scratch::costumeImages.end()) {
            Image *image = imgFind->second.get();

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
            params.opacity = 1.0f - (std::clamp(currentSprite->ghostEffect, 0.0f, 100.0f) * 0.01f);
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

#if !defined(PLATFORM_HAS_MOUSE) && !defined(PLATFORM_HAS_TOUCH)
    if (Input::mousePointer.isMoving) {
        SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 255, 255);
        SDL_FRect rect;
        rect.w = rect.h = 5;
        rect.x = (Input::mousePointer.x * Render::renderScale) + (window->getWidth() * 0.5);
        rect.y = (Input::mousePointer.y * -1 * Render::renderScale) + (window->getHeight() * 0.5);
        Input::mousePointer.x = std::clamp((float)Input::mousePointer.x, -Scratch::projectWidth * 0.5f, Scratch::projectWidth * 0.5f);
        Input::mousePointer.y = std::clamp((float)Input::mousePointer.y, -Scratch::projectHeight * 0.5f, Scratch::projectHeight * 0.5f);
        SDL_RenderRect(Sdlrenderer, &rect);
    }
#endif

    SDL_RenderPresent(Sdlrenderer);
}

void Renderer_SDL3::renderPenLayer() {
#ifndef __PS2__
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

    SDL_RenderTexture(Sdlrenderer, penTexture, nullptr, &renderRect);
#endif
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

            if (Scratch::hqpen) {
                // Recreate pen texture
                SDL_DestroyTexture(penTexture);
                penTexture = nullptr;
                initPen();
            }
        }

        return !window->shouldClose();
    }
    return false;
}
