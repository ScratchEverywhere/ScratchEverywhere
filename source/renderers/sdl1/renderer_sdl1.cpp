#include "renderer_sdl1.hpp"
#include "speech_manager_sdl1.hpp"
#include "value.hpp"
#include <window.hpp>
#include <windowing/sdl1/window_sdl1.hpp>

#include <SDL.h>
#include <SDL_gfxBlitFunc.h>
#include <SDL_gfxPrimitives.h>
#include <SDL_rotozoom.h>
#include <menuManager.hpp>

#include <algorithm>
#include <audio.hpp>
#include <cmath>
#include <cstdlib>
#include <downloader.hpp>
#include <image.hpp>
#include <image_sdl1.hpp>
#include <log.hpp>
#include <math.hpp>
#include <runtime.hpp>
#include <string>
#include <text.hpp>
#include <types.hpp>
#include <unordered_map>
#include <unzip.hpp>
#include <vector>

#ifdef __MINGW32__
#define filledCircleRGBA GFX_filledCircleRGBA
#define filledPolygonRGBA GFX_filledPolygonRGBA
#endif

SDL_Surface *mainSurface = nullptr;
static SDL_Surface *penSurface = nullptr;
static bool hasOverrideTarget = false;
static int overrideWidth = 0;
static int overrideHeight = 0;

namespace {
void drawBlackBars(SDL_Surface *surface, int screenWidth, int screenHeight) {
    float screenAspect = static_cast<float>(screenWidth) / screenHeight;
    float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;

    if (screenAspect > projectAspect) {
        // Vertical bars
        float scale = static_cast<float>(screenHeight) / Scratch::projectHeight;
        float scaledProjectWidth = Scratch::projectWidth * scale;
        float barWidth = (screenWidth - scaledProjectWidth) / 2.0f;

        SDL_Rect leftBar = {0, 0, static_cast<Uint16>(std::ceil(barWidth)), static_cast<Uint16>(screenHeight)};
        SDL_Rect rightBar = {static_cast<Sint16>(std::floor(screenWidth - barWidth)), 0, static_cast<Uint16>(std::ceil(barWidth)), static_cast<Uint16>(screenHeight)};

        SDL_FillRect(surface, &leftBar, SDL_MapRGB(surface->format, 0, 0, 0));
        SDL_FillRect(surface, &rightBar, SDL_MapRGB(surface->format, 0, 0, 0));
    } else if (screenAspect < projectAspect) {
        // Horizontal bars
        float scale = static_cast<float>(screenWidth) / Scratch::projectWidth;
        float scaledProjectHeight = Scratch::projectHeight * scale;
        float barHeight = (screenHeight - scaledProjectHeight) / 2.0f;

        SDL_Rect topBar = {0, 0, static_cast<Uint16>(screenWidth), static_cast<Uint16>(std::ceil(barHeight))};
        SDL_Rect bottomBar = {0, static_cast<Sint16>(std::floor(screenHeight - barHeight)), static_cast<Uint16>(screenWidth), static_cast<Uint16>(std::ceil(barHeight))};

        SDL_FillRect(surface, &topBar, SDL_MapRGB(surface->format, 0, 0, 0));
        SDL_FillRect(surface, &bottomBar, SDL_MapRGB(surface->format, 0, 0, 0));
    }
}
} // namespace

Renderer_SDL1::Renderer_SDL1() {
#if defined(VITA)
    int windowWidth = 960;
    int windowHeight = 544;
#else
    int windowWidth = 480;
    int windowHeight = 360;
#endif

    window = createWindow(windowWidth, windowHeight, "Scratch Everywhere!", WindowingBackends::SDL1);
    if (window->error.has_value()) {
        error = "Failed to init window: " + window->error.value();
        delete window;
        window = nullptr;
        return;
    }

    mainSurface = reinterpret_cast<SDL_Surface *>(window->getHandle());
}

Renderer_SDL1::~Renderer_SDL1() {
    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }

    if (penSurface) {
        SDL_FreeSurface(penSurface);
        penSurface = nullptr;
    }

    TextObject::cleanupText();

    if (window) {
        window->cleanup();
        delete window;
        window = nullptr;
    }

    SDL_Quit();
}

void Renderer_SDL1::setRenderTarget(void *renderTarget, int width, int height) {
    mainSurface = static_cast<SDL_Surface *>(renderTarget);
    overrideWidth = width;
    overrideHeight = height;
    hasOverrideTarget = true;
}

void Renderer_SDL1::clearRenderTarget() {
    hasOverrideTarget = false;
    if (window) {
        mainSurface = reinterpret_cast<SDL_Surface *>(window->getHandle());
    }
}

bool Renderer_SDL1::createSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerSDL1();
    return speechManager != nullptr;
}

void Renderer_SDL1::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

SpeechManager *Renderer_SDL1::getSpeechManager() {
    return speechManager;
}

int Renderer_SDL1::getWidth() {
    if (hasOverrideTarget) return overrideWidth;
    if (window) return window->getWidth();
    return 480;
}

int Renderer_SDL1::getHeight() {
    if (hasOverrideTarget) return overrideHeight;
    if (window) return window->getHeight();
    return 360;
}

float Renderer_SDL1::getPixelDensity() {
    return 1.0f;
}

bool Renderer_SDL1::initPen() {
    if (penSurface != nullptr) return true;

    if (Scratch::hqpen) {
        if (Scratch::projectWidth / static_cast<double>(getWidth()) < Scratch::projectHeight / static_cast<double>(getHeight()))
            penSurface = SDL_CreateRGBSurface(SDL_HWSURFACE, Scratch::projectWidth * (getHeight() / static_cast<double>(Scratch::projectHeight)), getHeight(), 32, RMASK, GMASK, BMASK, AMASK);
        else
            penSurface = SDL_CreateRGBSurface(SDL_HWSURFACE, getWidth(), Scratch::projectHeight * (getWidth() / static_cast<double>(Scratch::projectWidth)), 32, RMASK, GMASK, BMASK, AMASK);
    } else penSurface = SDL_CreateRGBSurface(SDL_HWSURFACE, Scratch::projectWidth, Scratch::projectHeight, 32, RMASK, GMASK, BMASK, AMASK);

    return true;
}

void Renderer_SDL1::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    penMoveAccurate(x1, y1, x2, y2, sprite);
}

void Renderer_SDL1::penDotFast(Sprite *sprite) {
    penDotAccurate(sprite);
}

void Renderer_SDL1::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);

    int penWidth = penSurface->w;
    int penHeight = penSurface->h;

    SDL_Surface *tempSurface = SDL_CreateRGBSurface(SDL_HWSURFACE, penWidth, penHeight, 32, RMASK, GMASK, BMASK, AMASK);
    SDL_FillRect(tempSurface, NULL, SDL_MapRGBA(tempSurface->format, 0, 0, 0, 0));
    SDL_SetAlpha(tempSurface, SDL_SRCALPHA, (100 - sprite->penData.color.transparency) / 100.0f * 255);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const double dx = x2 * scale - x1 * scale;
    const double dy = y2 * scale - y1 * scale;

    const double length = sqrt(dx * dx + dy * dy);
    const double drawWidth = (sprite->penData.size / 2.0f) * scale;

    if (length > 0) {
        const double nx = dx / length;
        const double ny = dy / length;

        int16_t vx[4], vy[4];
        vx[0] = static_cast<int16_t>(x1 * scale + penWidth / 2.0f - ny * drawWidth);
        vy[0] = static_cast<int16_t>(-y1 * scale + penHeight / 2.0f + nx * drawWidth);
        vx[1] = static_cast<int16_t>(x1 * scale + penWidth / 2.0f + ny * drawWidth);
        vy[1] = static_cast<int16_t>(-y1 * scale + penHeight / 2.0f - nx * drawWidth);
        vx[2] = static_cast<int16_t>(x2 * scale + penWidth / 2.0f + ny * drawWidth);
        vy[2] = static_cast<int16_t>(-y2 * scale + penHeight / 2.0f - nx * drawWidth);
        vx[3] = static_cast<int16_t>(x2 * scale + penWidth / 2.0 - ny * drawWidth);
        vy[3] = static_cast<int16_t>(-y2 * scale + penHeight / 2.0f + nx * drawWidth);

        filledPolygonRGBA(tempSurface, vx, vy, 4, rgbColor.r, rgbColor.g, rgbColor.b, 255);
    }

    filledCircleRGBA(tempSurface, x1 * scale + penWidth / 2.0f, -y1 * scale + penHeight / 2.0f, drawWidth, rgbColor.r, rgbColor.g, rgbColor.b, 255);
    filledCircleRGBA(tempSurface, x2 * scale + penWidth / 2.0f, -y2 * scale + penHeight / 2.0f, drawWidth, rgbColor.r, rgbColor.g, rgbColor.b, 255);

    SDL_gfxBlitRGBA(tempSurface, NULL, penSurface, NULL);
    SDL_FreeSurface(tempSurface);
}

void Renderer_SDL1::penDotAccurate(Sprite *sprite) {
    int penWidth = penSurface->w;
    int penHeight = penSurface->h;

    SDL_Surface *tempSurface = SDL_CreateRGBSurface(SDL_HWSURFACE, penWidth, penHeight, 32, RMASK, GMASK, BMASK, AMASK);
    SDL_FillRect(tempSurface, NULL, SDL_MapRGBA(tempSurface->format, 0, 0, 0, 0));
    SDL_SetAlpha(tempSurface, SDL_SRCALPHA, (100 - sprite->penData.color.transparency) / 100.0f * 255);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));

    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    filledCircleRGBA(tempSurface, sprite->xPosition * scale + penWidth / 2.0f, -sprite->yPosition * scale + penHeight / 2.0f, (sprite->penData.size / 2.0f) * scale, rgbColor.r, rgbColor.g, rgbColor.b, 255);

    SDL_gfxBlitRGBA(tempSurface, NULL, penSurface, NULL);
    SDL_FreeSurface(tempSurface);
}

void Renderer_SDL1::penStamp(Sprite *sprite) {
    const auto &imgFind = Scratch::costumeImages.find(sprite->costumes[sprite->currentCostume].fullName);
    if (imgFind == Scratch::costumeImages.end()) {
        Log::logWarning("Invalid Image for Stamp");
        return;
    }

    Image_SDL1 *image = reinterpret_cast<Image_SDL1 *>(imgFind->second.get());
    bool flip = false;
    const bool isSVG = sprite->costumes[sprite->currentCostume].isSVG;
    Render::calculateRenderPosition(sprite, isSVG);
    float renderX = sprite->renderInfo.renderX;
    float renderY = sprite->renderInfo.renderY;
    float renderScale = 1.0f;

    if (sprite->rotationStyle == sprite->LEFT_RIGHT && sprite->rotation < 0) {
        flip = true;
    }

    // Pen mapping stuff
    const auto &cords = Scratch::screenToScratchCoords(renderX, renderY, getWidth(), getHeight());
    renderX = cords.first + Scratch::projectWidth / 2.0f;
    renderY = -cords.second + Scratch::projectHeight / 2.0f;

    if (Scratch::hqpen) {
        renderScale = sprite->renderInfo.renderScaleY;
        const double scale = (penSurface->h / static_cast<double>(Scratch::projectHeight));
        renderX *= scale;
        renderY *= scale;
    } else {
        renderScale = sprite->size / 100.0f;
    }

    // set ghost effect
    float ghost = std::clamp(sprite->ghostEffect, 0.0f, 100.0f);
    Uint8 alpha = static_cast<Uint8>(255 * (1.0f - ghost / 100.0f));
    SDL_SetAlpha(image->texture, SDL_SRCALPHA, alpha);

    SDL_Surface *finalSurface = rotozoomSurfaceXY(image->texture,
                                                  -Math::radiansToDegrees(sprite->renderInfo.renderRotation),
                                                  renderScale,
                                                  renderScale,
                                                  SMOOTHING_OFF);

    if (flip) {
        SDL_Surface *flipped = zoomSurface(finalSurface, -1, 1, 0);
        SDL_FreeSurface(finalSurface);
        finalSurface = flipped;
    }

    SDL_Rect dest;
    dest.x = renderX - (finalSurface->w * sprite->renderInfo.renderScaleX / 2);
    dest.y = renderY - (finalSurface->h * sprite->renderInfo.renderScaleY / 2);

    SDL_gfxBlitRGBA(finalSurface, NULL, penSurface, &dest);
    SDL_FreeSurface(finalSurface);
}

void Renderer_SDL1::penClear() {
    if (!penSurface || penSurface == nullptr) return;
    SDL_FillRect(penSurface, NULL, SDL_MapRGBA(penSurface->format, 0, 0, 0, 0));
}

bool Renderer_SDL1::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    if (penSurface == nullptr) return false;
    const double scale = penSurface->h / static_cast<double>(Scratch::projectHeight);
    const int px = static_cast<int>(std::floor(x * scale + penSurface->w / 2.0));
    const int py = static_cast<int>(std::floor(-y * scale + penSurface->h / 2.0));
    if (px < 0 || py < 0 || px >= penSurface->w || py >= penSurface->h) return false;

    if (SDL_MUSTLOCK(penSurface)) SDL_LockSurface(penSurface);
    const Uint32 pixel = *reinterpret_cast<const Uint32 *>(static_cast<const Uint8 *>(penSurface->pixels) + py * penSurface->pitch + px * 4);
    if (SDL_MUSTLOCK(penSurface)) SDL_UnlockSurface(penSurface);
    SDL_GetRGBA(pixel, penSurface->format, &r, &g, &b, &a);
    return a != 0;
}

void Renderer_SDL1::cleanupPen() {
    if (penSurface != nullptr) {
        SDL_FreeSurface(penSurface);
        penSurface = nullptr;
    }
}

void Renderer_SDL1::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (!hasFrameBegan) {
        SDL_FillRect(mainSurface, NULL, SDL_MapRGB(mainSurface->format, colorR, colorG, colorB));
        hasFrameBegan = true;
    }
}

void Renderer_SDL1::endFrame(bool shouldFlush) {
    SDL_Surface *windowSurface = static_cast<SDL_Surface *>(window ? window->getHandle() : nullptr);
    if (windowSurface && mainSurface == windowSurface) {
        SDL_Flip(windowSurface);
    }
    SDL_Delay(16);
    hasFrameBegan = false;
}

void Renderer_SDL1::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    SDL_Rect rect = {static_cast<Sint16>(x - (w / 2)), static_cast<Sint16>(y - (h / 2)), static_cast<Uint16>(w), static_cast<Uint16>(h)};
    SDL_FillRect(mainSurface, &rect, SDL_MapRGBA(mainSurface->format, colorR, colorG, colorB, colorA));
}

void Renderer_SDL1::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
}

void Renderer_SDL1::setClip(int x, int y, int w, int h) {
    if (!mainSurface) return;

    const int left = std::clamp(x, 0, mainSurface->w);
    const int top = std::clamp(y, 0, mainSurface->h);
    const int right = std::clamp(x + w, 0, mainSurface->w);
    const int bottom = std::clamp(y + h, 0, mainSurface->h);

    SDL_Rect clipRect = {
        static_cast<Sint16>(left),
        static_cast<Sint16>(top),
        static_cast<Uint16>(right - left),
        static_cast<Uint16>(bottom - top)};
    SDL_SetClipRect(mainSurface, &clipRect);
}

void Renderer_SDL1::clearClip() {
    if (!mainSurface) return;
    SDL_SetClipRect(mainSurface, nullptr);
}

void Renderer_SDL1::renderSprites() {
    SDL_FillRect(mainSurface, NULL, SDL_MapRGB(mainSurface->format, 255, 255, 255));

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

    drawBlackBars(mainSurface, getWidth(), getHeight());
    MenuManager::render();
    Render::renderTouchControls();

    if (window) window->swapBuffers();
}

void Renderer_SDL1::renderPenLayer() {
    if (penSurface == nullptr) return;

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

    SDL_Surface *zoomedSurface = zoomSurface(penSurface, (float)renderRect.w / penSurface->w, (float)renderRect.h / penSurface->h, SMOOTHING_OFF);
    SDL_BlitSurface(zoomedSurface, NULL, mainSurface, &renderRect);
    SDL_FreeSurface(zoomedSurface);
}

bool Renderer_SDL1::appShouldRun() {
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
                int width, height;
                if (Scratch::projectWidth / static_cast<double>(currentW) < Scratch::projectHeight / static_cast<double>(currentH)) {
                    width = Scratch::projectWidth * (currentH / static_cast<double>(Scratch::projectHeight));
                    height = currentH;
                } else {
                    width = currentW;
                    height = Scratch::projectHeight * (currentW / static_cast<double>(Scratch::projectWidth));
                }

                SDL_Surface *zoomedSurface = zoomSurface(penSurface, (double)width / penSurface->w, (double)height / penSurface->h, SMOOTHING_OFF);
                SDL_FreeSurface(penSurface);
                penSurface = zoomedSurface;
            }
        }

        return !window->shouldClose();
    }
    return false;
}
