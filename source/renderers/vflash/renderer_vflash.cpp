#include "renderer_vflash.hpp"
#include "image_vflash.hpp"
#include "speech_manager_vflash.hpp"
#include <window.hpp>

#include <algorithm>
#include <audio.hpp>
#include <cmath>
#include <image.hpp>
#include <input.hpp>
#include <log.hpp>
#include <menuManager.hpp>
#include <platforms/vflash/save_states.hpp>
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

static std::vector<SDL_Vertex> penVerts;
// Queued pen geometry is drawn early past this size, so long strokes can't exhaust the 16 MB of RAM.
static constexpr size_t kPenVertsFlushThreshold = 6000;

// Draws the queued pen geometry. The pen texture must be the render target.
static void drawPenVerts(SDL_Renderer *renderer) {
    if (penVerts.empty()) return;
    Replay::DrawScope drawTime;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer, nullptr, penVerts.data(), static_cast<int>(penVerts.size()), nullptr, 0);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    penVerts.clear();
}

static void flushPenVertsIfLarge(SDL_Renderer *renderer) {
    if (penVerts.size() < kPenVertsFlushThreshold || penTexture == nullptr) return;
    SDL_Texture *previous = SDL_GetRenderTarget(renderer);
    SDL_SetRenderTarget(renderer, penTexture);
    drawPenVerts(renderer);
    SDL_SetRenderTarget(renderer, previous);
}

static void pushPenCircle(float x, float y, double radius, unsigned int segments, const SDL_Color &color) {
    const auto &unit = Render::penCircleUnitTable(segments);
    for (unsigned int i = 0; i < segments; ++i) {
        penVerts.push_back({{x, y}, color, {0.0f, 0.0f}});
        penVerts.push_back({{x + static_cast<float>(unit[i].first * radius), y + static_cast<float>(unit[i].second * radius)}, color, {0.0f, 0.0f}});
        penVerts.push_back({{x + static_cast<float>(unit[i + 1].first * radius), y + static_cast<float>(unit[i + 1].second * radius)}, color, {0.0f, 0.0f}});
    }
}

static std::vector<uint8_t> penColorPixels;
static SDL_Rect penColorRect = {0, 0, 0, 0};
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

Renderer_VFlash::Renderer_VFlash() {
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
    int windowWidth = 320;
    int windowHeight = 240;
#endif

    window = createWindow(windowWidth, windowHeight, "Scratch Everywhere!", WindowingBackends::SDL2);
    if (window->error.has_value()) {
        error = "Failed to init window: " + window->error.value();
        delete window;
        window = nullptr;
        return;
    }
#if defined(WEBOS) || defined(__PSP__)
    uint32_t sdlFlags = SDL_RENDERER_ACCELERATED;
#else
    uint32_t sdlFlags = SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC;
#endif
    Sdlrenderer = SDL_CreateRenderer((SDL_Window *)window->getHandle(), -1, sdlFlags);
    if (Sdlrenderer == nullptr) {
        error = "Could not create renderer: " + std::string(SDL_GetError());
        return;
    }
}

Renderer_VFlash::~Renderer_VFlash() {
    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }

    if (penTexture != nullptr) SDL_DestroyTexture(penTexture);
    if (stageBackdropTexture != nullptr) {
        SDL_DestroyTexture(stageBackdropTexture);
        stageBackdropTexture = nullptr;
    }

    TextObject::cleanupText();
    SDL_DestroyRenderer(Sdlrenderer);

    if (window) {
        window->cleanup();
        delete window;
        window = nullptr;
    }

    SDL_Quit();
}

void Renderer_VFlash::setRenderTarget(void *renderTarget, int width, int height) {
    mainRenderTarget = static_cast<SDL_Texture *>(renderTarget);
    overrideWidth = width;
    overrideHeight = height;
    hasOverrideTarget = true;
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
}

void Renderer_VFlash::clearRenderTarget() {
    mainRenderTarget = nullptr;
    hasOverrideTarget = false;
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
}

bool Renderer_VFlash::createSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerVFlash();
    return speechManager != nullptr;
}

void Renderer_VFlash::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

SpeechManager *Renderer_VFlash::getSpeechManager() {
    return speechManager;
}

int Renderer_VFlash::getWidth() {
    if (hasOverrideTarget) return overrideWidth;
    if (window) return window->getWidth();
    return 480;
}

int Renderer_VFlash::getHeight() {
    if (hasOverrideTarget) return overrideHeight;
    if (window) return window->getHeight();
    return 360;
}

float Renderer_VFlash::getPixelDensity() {
    if (window) return window->getPixelDensity();
    return 1.0f;
}

bool Renderer_VFlash::initPen() {
    if (penTexture != nullptr) return true;

    penTexture = SDL_CreateTexture(Sdlrenderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, 240, 180);

    // Clear the texture
    SDL_SetTextureBlendMode(penTexture, SDL_BLENDMODE_BLEND);
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 0, 0);
    SDL_RenderClear(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
    return true;
}

void Renderer_VFlash::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = (100.0 - sprite->penData.color.transparency) / 100.0 * 255.0;

    int penWidth = 640;
    int penHeight = 480;
    SDL_QueryTexture(penTexture, nullptr, nullptr, &penWidth, &penHeight);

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

    // squarey
    penVerts.push_back(v0);
    penVerts.push_back(v1);
    penVerts.push_back(v2);

    penVerts.push_back(v1);
    penVerts.push_back(v3);
    penVerts.push_back(v2);
    flushPenVertsIfLarge(Sdlrenderer);
}

void Renderer_VFlash::penDotFast(Sprite *sprite) {
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = (100.0 - sprite->penData.color.transparency) / 100.0 * 255.0;

    int penWidth = 640;
    int penHeight = 480;
    SDL_QueryTexture(penTexture, nullptr, nullptr, &penWidth, &penHeight);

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

    // squarey
    penVerts.push_back(v0);
    penVerts.push_back(v1);
    penVerts.push_back(v2);

    penVerts.push_back(v1);
    penVerts.push_back(v3);
    penVerts.push_back(v2);
    flushPenVertsIfLarge(Sdlrenderer);
}

void Renderer_VFlash::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = (100.0 - sprite->penData.color.transparency) / 100.0 * 255.0;

    int penWidth = 640;
    int penHeight = 480;
    SDL_QueryTexture(penTexture, nullptr, nullptr, &penWidth, &penHeight);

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

    const unsigned int circleSegments = Render::penCapSegments(drawWidth, 8.0, sprite->penData.size);
    pushPenCircle(sx1, sy1, drawWidth, circleSegments, sdlColor);
    pushPenCircle(sx2, sy2, drawWidth, circleSegments, sdlColor);
    flushPenVertsIfLarge(Sdlrenderer);
}

void Renderer_VFlash::penDotAccurate(Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = static_cast<Uint8>((100.0 - sprite->penData.color.transparency) / 100.0 * 255.0);

    int penWidth = 640;
    int penHeight = 480;
    SDL_QueryTexture(penTexture, nullptr, nullptr, &penWidth, &penHeight);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const float sx = static_cast<float>((sprite->xPosition + penOffset) * scale + penWidth / 2.0);
    const float sy = static_cast<float>(-(sprite->yPosition + penOffset) * scale + penHeight / 2.0);

    const float radius = static_cast<float>((sprite->penData.size / 2.0f) * scale);

    const SDL_Color sdlColor = {
        static_cast<uint8_t>(rgbColor.r),
        static_cast<uint8_t>(rgbColor.g),
        static_cast<uint8_t>(rgbColor.b),
        static_cast<uint8_t>(alpha)};

    pushPenCircle(sx, sy, radius, Render::penCapSegments(radius, 16.0, sprite->penData.size), sdlColor);
    flushPenVertsIfLarge(Sdlrenderer);
}

void Renderer_VFlash::penStamp(Sprite *sprite) {
    Image *image = sprite->currentCostumeImage;
    if (!image) return;

    const Costume &costume = sprite->costumes[sprite->currentCostume];

    SDL_SetRenderTarget(Sdlrenderer, penTexture);

    // clear line draw queue so stamp can be rendered on top
    drawPenVerts(Sdlrenderer);

    const bool isSVG = costume.isSVG;
    Render::calculateRenderPosition(sprite, isSVG);

    // Pen mapping stuff
    const auto &cords = Scratch::screenToScratchCoords(sprite->renderInfo.renderX, sprite->renderInfo.renderY, getWidth(), getHeight());
    float penX = cords.first + Scratch::projectWidth / 2.0f;
    float penY = -cords.second + Scratch::projectHeight / 2.0f;

    float penScale;
    int penWidth = 240;
    int penHeight = 180;
    SDL_QueryTexture(penTexture, nullptr, nullptr, &penWidth, &penHeight);
    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));
    penX *= scale;
    penY *= scale;
    penScale = sprite->renderInfo.renderScaleY;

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

    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
}

void Renderer_VFlash::penClear() {
    if (!penTexture || penTexture == nullptr) return;
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    SDL_SetRenderDrawColor(Sdlrenderer, 0, 0, 0, 0);
    SDL_RenderClear(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
    if (!penVerts.empty()) penVerts.clear();
}

void Renderer_VFlash::cleanupPen() {
    if (penTexture != nullptr) {
        SDL_DestroyTexture(penTexture);
        penTexture = nullptr;
    }
    penVerts.clear();
    penVerts.shrink_to_fit();
}

size_t Renderer_VFlash::penColorBytes() const { return penColorPixels.capacity(); }

void Renderer_VFlash::releasePenColor() {
    std::vector<uint8_t>().swap(penColorPixels);
    penColorRect = {0, 0, 0, 0};
}

void Renderer_VFlash::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    penColorPixels.clear();
    penColorRect = {0, 0, 0, 0};
    if (penTexture == nullptr) return;

    SDL_QueryTexture(penTexture, nullptr, nullptr, &penColorTexW, &penColorTexH);
    penColorScale = penColorTexH / static_cast<double>(Scratch::projectHeight);

    const int x0 = std::clamp(static_cast<int>(std::floor(minX * penColorScale + penColorTexW / 2.0)) - 1, 0, penColorTexW);
    const int y0 = std::clamp(static_cast<int>(std::floor(-maxY * penColorScale + penColorTexH / 2.0)) - 1, 0, penColorTexH);
    const int x1 = std::clamp(static_cast<int>(std::ceil(maxX * penColorScale + penColorTexW / 2.0)) + 2, 0, penColorTexW);
    const int y1 = std::clamp(static_cast<int>(std::ceil(-minY * penColorScale + penColorTexH / 2.0)) + 2, 0, penColorTexH);
    if (x1 <= x0 || y1 <= y0) return;

    SDL_Texture *previous = SDL_GetRenderTarget(Sdlrenderer);
    SDL_SetRenderTarget(Sdlrenderer, penTexture);
    drawPenVerts(Sdlrenderer);

    const SDL_Rect rect = {x0, y0, x1 - x0, y1 - y0};
    penColorPixels.resize(static_cast<size_t>(rect.w) * rect.h * 4);
    if (SDL_RenderReadPixels(Sdlrenderer, &rect, SDL_PIXELFORMAT_RGBA32, penColorPixels.data(), rect.w * 4) == 0) penColorRect = rect;
    else penColorPixels.clear();
    SDL_SetRenderTarget(Sdlrenderer, previous);
}

bool Renderer_VFlash::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    if (penColorPixels.empty()) return false;
    const int px = static_cast<int>(std::floor(x * penColorScale + penColorTexW / 2.0)) - penColorRect.x;
    const int py = static_cast<int>(std::floor(-y * penColorScale + penColorTexH / 2.0)) - penColorRect.y;
    if (px < 0 || py < 0 || px >= penColorRect.w || py >= penColorRect.h) return false;
    const uint8_t *pixel = &penColorPixels[(static_cast<size_t>(py) * penColorRect.w + px) * 4];
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    a = pixel[3];
    return a != 0;
}

void Renderer_VFlash::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (!hasFrameBegan) {
        SDL_SetRenderDrawColor(Sdlrenderer, colorR, colorG, colorB, 255);
        SDL_RenderClear(Sdlrenderer);
        hasFrameBegan = true;
    }
}

void Renderer_VFlash::endFrame(bool shouldFlush) {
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

void Renderer_VFlash::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    SolidBlendScope blend(Sdlrenderer, colorA);
    SDL_SetRenderDrawColor(Sdlrenderer, colorR, colorG, colorB, colorA);
    SDL_Rect rect = {x - (w / 2), y - (h / 2), w, h};
    SDL_RenderFillRect(Sdlrenderer, &rect);
}

void Renderer_VFlash::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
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

void Renderer_VFlash::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    if (radii.isZero()) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
        return;
    }

    // The GPU takes one command list per triangle and the outline below needs about 18, so
    // opaque boxes are built from a few filled rectangles, one per run of equally wide rows.
    if (colorA == 255) {
        const int maxRadius = std::min(w, h) / 2;
        const int left = x - w / 2, top = y - h / 2;
        const auto inset = [&](int radius, int row) {
            radius = std::clamp(radius, 0, maxRadius);
            if (row >= radius) return 0;
            const float dy = radius - row - 0.5f;
            return static_cast<int>(std::lround(radius - std::sqrt(radius * radius - dy * dy)));
        };
        const auto leftInset = [&](int row) { return std::max(inset(radii.topLeft, row), inset(radii.bottomLeft, h - 1 - row)); };
        const auto rightInset = [&](int row) { return std::max(inset(radii.topRight, row), inset(radii.bottomRight, h - 1 - row)); };

        SDL_SetRenderDrawColor(Sdlrenderer, colorR, colorG, colorB, colorA);
        for (int row = 0; row < h;) {
            const int l = leftInset(row), r = rightInset(row);
            int end = row + 1;
            while (end < h && leftInset(end) == l && rightInset(end) == r)
                ++end;
            const SDL_Rect rect = {left + l, top + row, w - l - r, end - row};
            SDL_RenderFillRect(Sdlrenderer, &rect);
            row = end;
        }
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

void Renderer_VFlash::setClip(int x, int y, int w, int h) {
    SDL_Rect clipRect = {
        x,
        y,
        std::max(0, w),
        std::max(0, h)};
    SDL_RenderSetClipRect(Sdlrenderer, &clipRect);
}

void Renderer_VFlash::clearClip() {
    SDL_RenderSetClipRect(Sdlrenderer, nullptr);
}


static void renderSaveStateMessage(SDL_Renderer *renderer, int screenWidth) {
    static std::unique_ptr<TextObject> label;
    const std::string &message = VFlashSaveStates::message();
    if (message.empty()) {
        label.reset();
        return;
    }
    if (!label) {
        label = createTextObject(message, 0, 0);
        label->setScale(0.5f);
    } else if (label->getText() != message) {
        label->setText(message);
    }
    const std::vector<float> size = label->getSize();
    const SDL_Rect box = {static_cast<int>(screenWidth - size[0]) / 2 - 6, 8, static_cast<int>(size[0]) + 12, static_cast<int>(size[1]) + 6};
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderFillRect(renderer, &box);
    label->render(screenWidth / 2, box.y + box.h / 2);
}

void Renderer_VFlash::renderSprites() {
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

            if (currentSprite->isStage) {
                Image_VFlash *sdlImg = static_cast<Image_VFlash *>(image);
                const std::string &backdropId = currentSprite->costumes[currentSprite->currentCostume].fullName;
                if (!stageBackdropTexture) {
                    stageBackdropTexture = SDL_CreateTexture(Sdlrenderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, 240, 180);
                    if (stageBackdropTexture) {
                        SDL_SetTextureBlendMode(stageBackdropTexture, SDL_BLENDMODE_BLEND);
                    }
                }
                if (stageBackdropTexture && (activeStageBackdropId != backdropId || activeStageBackdropVersion != sdlImg->stagePixelVersion)) {
                    if (sdlImg->uploadToTexture(stageBackdropTexture)) {
                        activeStageBackdropId = backdropId;
                        activeStageBackdropVersion = sdlImg->stagePixelVersion;
                    }
                }
                if (stageBackdropTexture) {
                    sdlImg->renderWithTexture(params, stageBackdropTexture);
                } else {
                    image->render(params);
                }
            } else {
                image->render(params);
            }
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
    renderSaveStateMessage(Sdlrenderer, getWidth());

    SDL_RenderPresent(Sdlrenderer);
    VFlashSaveStates::messageShown();
}

void Renderer_VFlash::renderPenLayer() {
    if (!penVerts.empty()) {
        SDL_SetRenderTarget(Sdlrenderer, penTexture);
        drawPenVerts(Sdlrenderer);
        SDL_SetRenderTarget(Sdlrenderer, mainRenderTarget);
    }

    SDL_Rect renderRect = {0, 0, 0, 0};

    int penW = 240;
    int penH = 180;
    SDL_QueryTexture(penTexture, nullptr, nullptr, &penW, &penH);
    renderRect = {(getWidth() - penW) / 2, (getHeight() - penH) / 2, penW, penH};

    SDL_RenderCopy(Sdlrenderer, penTexture, nullptr, &renderRect);
}

bool Renderer_VFlash::appShouldRun() {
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
            }
        }

        return !window->shouldClose();
    }
    return false;
}
