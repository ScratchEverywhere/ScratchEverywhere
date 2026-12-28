#ifdef __XBOX__
#include <platforms/xbox/backend_names.hpp>
#endif
#include "input.hpp"
#include "interpolation.hpp"
#include "renderer.hpp"
#include "settings.hpp"
#include <algorithm>
#include <cmath>
#include <log.hpp>
#include <memory>
#include <memory_monitor.hpp>
#include <pixel_snap.hpp>
#include <touch_controls.hpp>

#ifdef RENDERER_XBOX360
#include <renderer_xbox360.hpp>
#endif

#ifdef RENDERER_OPENGL_CORE
#include "renderer_gl_core.hpp"
#endif
#ifdef RENDERER_OPENGL
#include "renderer_gl.hpp"
#endif
#ifdef RENDERER_XBOX
#include "renderer_xbox.hpp"
#endif
#ifdef RENDERER_GX2
#include "renderer_gx2.hpp"
#endif
#ifdef RENDERER_SDL3
#include "renderer_sdl3.hpp"
#endif
#ifdef RENDERER_SDL2
#include "renderer_sdl2.hpp"
#endif
#ifdef RENDERER_VFLASH
#include "renderer_vflash.hpp"
#endif
#ifdef RENDERER_SDL1
#include "renderer_sdl1.hpp"
#endif
#ifdef RENDERER_GDI
#include "renderer_gdi.hpp"
#endif
#ifdef RENDERER_CITRO2D
#include "renderer_c2d.hpp"
#endif
#ifdef RENDERER_GL2D
#include "renderer_gl2d.hpp"
#endif
#ifdef RENDERER_PLAYDATE
#include "renderer_playdate.hpp"
#endif
#ifdef RENDERER_D3D9
#include "renderer_d3d9.hpp"
#endif
#ifdef RENDERER_METAL
#include "renderer_metal.hpp"
#endif
#ifdef RENDERER_HEADLESS
#include "renderer_headless.hpp"
#endif
#ifdef RENDERER_FLATLAND
#include "renderer_flatland.hpp"
#endif

Renderer *globalRenderer = nullptr;

Renderer::Renderer() {}

namespace Render {
Renderers currentRenderer = Renderers::_count;
float renderScale = 1.0f;

double penAlignOffset(const Sprite *sprite) {
    const double size = sprite->penData.size;
    return (size == 1.0 || size == 3.0) ? 0.5 : 0.0;
}

size_t penColorBudget() {
    if (MemoryMonitor::pressure() != MemoryMonitor::Pressure::Ok) return 0;
#if defined(__NDS__) || defined(__3DS__) || defined(WII) || defined(GAMECUBE) || defined(PSP) || defined(__PSP__) || defined(__XBOX__) || defined(__PLAYDATE__)
    return 128 * 1024;
#elif defined(VITA)
    return 1024 * 1024;
#else
    return 8 * 1024 * 1024;
#endif
}

void freeUnusedPenColor() {
    constexpr int maxIdleFrames = 120;
    if (globalRenderer && ++globalRenderer->penColorIdleFrames == maxIdleFrames) globalRenderer->releasePenColor();
}

void updateVsync() {
    if (!globalRenderer || !globalRenderer->window) return;
    WindowSE *window = globalRenderer->window;
    const int refreshRate = static_cast<int>(std::lround(window->getRefreshRate()));
    const bool requested = Scratch::FPS >= 999;
    const bool vsync = requested || (refreshRate > 0 && Scratch::FPS <= refreshRate);
    window->setVsync(vsync);
}

VirtualCursor getVirtualCursor(float screenWidth, float screenHeight) {
    VirtualCursor cursor;
    if (!Input::mousePointer.isMoving) return cursor;
    Input::clampMouseToStage();
    cursor.visible = true;
    cursor.x = static_cast<int>(Input::mousePointer.x * renderScale + screenWidth * 0.5f);
    cursor.y = static_cast<int>(-Input::mousePointer.y * renderScale + screenHeight * 0.5f);
    cursor.outer = std::max(7, static_cast<int>(std::lround(7.0f * renderScale)) | 1); // keep it odd so it centres on a pixel
    cursor.inner = cursor.outer - 2;
    return cursor;
}
RenderModes renderMode = Render::TOP_SCREEN_ONLY;

std::unordered_map<std::string, Monitor> monitors;
} // namespace Render

Renderer *Render::getGlobalRenderer() {
    return globalRenderer;
}

const std::vector<std::string> Render::getAvailableRenderers() {
    std::vector<std::string> renderers;

    auto add = [&](Renderers r) {
        uint8_t id = static_cast<uint8_t>(r);
        renderers.push_back(RendererNames[id]);
    };

#ifdef RENDERER_OPENGL_CORE
    add(Renderers::OpenGLCore);
#endif
#ifdef RENDERER_OPENGL
    add(Renderers::OpenGL);
#endif
#ifdef RENDERER_D3D9
    add(Renderers::D3D9);
#endif
#if defined(RENDERER_METAL) && defined(WINDOWING_COCOA)
    add(Renderers::Metal);
#endif
#ifdef RENDERER_XBOX
    add(Renderers::Xbox);
#endif
#ifdef RENDERER_GX2
    add(Renderers::GX2);
#endif
#ifdef RENDERER_SDL3
    add(Renderers::SDL3);
#endif
#ifdef RENDERER_SDL2
    add(Renderers::SDL2);
#endif
#ifdef RENDERER_VFLASH
    add(Renderers::VFlash);
#endif
#ifdef RENDERER_SDL1
    add(Renderers::SDL1);
#endif
#ifdef RENDERER_GDI
    add(Renderers::GDI);
#endif
#ifdef RENDERER_CITRO2D
    add(Renderers::Citro2D);
#endif
#ifdef RENDERER_GL2D
    add(Renderers::GL2D);
#endif
#ifdef RENDERER_PLAYDATE
    add(Renderers::Playdate);
#endif
#ifdef RENDERER_XBOX360
    add(Renderers::Xbox360);
#endif
#ifdef RENDERER_HEADLESS
    add(Renderers::Headless);
#endif
#ifdef RENDERER_FLATLAND
    add(Renderers::Flatland);
#endif

    return renderers;
}

bool Render::init() {

    const auto j = SettingsManager::getConfigSettings();
    uint8_t startIndex = 0;
    bool found = false;

    // usually only a run argument would change currentRenderer at this point
    if (currentRenderer != Renderers::_count) {
        startIndex = static_cast<uint8_t>(currentRenderer);
        found = true;
    }

    if (!found && j.contains("Renderer") && j["Renderer"].is_string()) {
        std::string rendererString = j["Renderer"].get<std::string>();
#ifdef __XBOX__
        rendererString = XboxBackend::rendererName(rendererString);
#endif
        for (auto &r : RendererNames) {
            if (r == rendererString) {
                Log::log("Initializing " + rendererString + " renderer from settings...");
                found = true;
                break;
            }
            startIndex++;
        }
    }
    if (!found) {
        Log::logWarning("No renderer found in settings, initializing default...");
        startIndex = 0;
    }

    uint8_t totalBackends = static_cast<uint8_t>(Renderers::_count);
    for (uint8_t step = 0; step < totalBackends; ++step) {
        uint8_t i = (startIndex + step) % totalBackends;
        auto rendererName = static_cast<Renderers>(i);

        switch (rendererName) {
        case Renderers::OpenGLCore: {
#ifdef RENDERER_OPENGL_CORE
            Render::currentRenderer = Renderers::OpenGLCore;
            globalRenderer = new Renderer_GLCore;
            break;
#else
            continue;
#endif
        }
        case Renderers::OpenGL: {
#ifdef RENDERER_OPENGL
            Render::currentRenderer = Renderers::OpenGL;
            globalRenderer = new Renderer_GL;
            break;
#else
            continue;
#endif
        }
        case Renderers::Metal: {
#if defined(RENDERER_METAL) && defined(WINDOWING_COCOA)
            Render::currentRenderer = Renderers::Metal;
            globalRenderer = new Renderer_Metal;
            break;
#else
            continue;
#endif
        }
        case Renderers::D3D9: {
#ifdef RENDERER_D3D9
            Render::currentRenderer = Renderers::D3D9;
            globalRenderer = new Renderer_D3D9;
            break;
#else
            continue;
#endif
        }
        case Renderers::Xbox360: {
#ifdef RENDERER_XBOX360
            Render::currentRenderer = Renderers::Xbox360;
            globalRenderer = new Renderer_Xbox360;
            break;
#else
            continue;
#endif
        }
        case Renderers::Xbox: {
#ifdef RENDERER_XBOX
            Render::currentRenderer = Renderers::Xbox;
            globalRenderer = new Renderer_Xbox;
            break;
#else
            continue;
#endif
        }
        case Renderers::GX2: {
#ifdef RENDERER_GX2
            Render::currentRenderer = Renderers::GX2;
            globalRenderer = new Renderer_GX2;
            break;
#else
            continue;
#endif
        }
        case Renderers::SDL3: {
#ifdef RENDERER_SDL3
            Render::currentRenderer = Renderers::SDL3;
            globalRenderer = new Renderer_SDL3;
            break;
#else
            continue;
#endif
        }
        case Renderers::SDL2: {
#ifdef RENDERER_SDL2
            Render::currentRenderer = Renderers::SDL2;
            globalRenderer = new Renderer_SDL2;
            break;
#else
            continue;
#endif
        }
        case Renderers::VFlash: {
#ifdef RENDERER_VFLASH
            Render::currentRenderer = Renderers::VFlash;
            globalRenderer = new Renderer_VFlash;
            break;
#else
            continue;
#endif
        }
        case Renderers::SDL1: {
#ifdef RENDERER_SDL1
            Render::currentRenderer = Renderers::SDL1;
            globalRenderer = new Renderer_SDL1;
            break;
#else
            continue;
#endif
        }
        case Renderers::Citro2D: {
#ifdef RENDERER_CITRO2D
            Render::currentRenderer = Renderers::Citro2D;
            globalRenderer = new Renderer_C2D;
            break;
#else
            continue;
#endif
        }
        case Renderers::GL2D: {
#ifdef RENDERER_GL2D
            Render::currentRenderer = Renderers::GL2D;
            globalRenderer = new Renderer_GL2D;
            break;
#else
            continue;
#endif
        }
        case Renderers::Playdate: {
#ifdef RENDERER_PLAYDATE
            Render::currentRenderer = Renderers::Playdate;
            globalRenderer = new Renderer_Playdate;
            break;
#else
            continue;
#endif
        }
        case Renderers::GDI: {
#ifdef RENDERER_GDI
            Render::currentRenderer = Renderers::GDI;
            globalRenderer = new Renderer_GDI;
            break;
#else
            continue;
#endif
        }
        case Renderers::Headless: {
#ifdef RENDERER_HEADLESS
            Render::currentRenderer = Renderers::Headless;
            globalRenderer = new Renderer_Headless;
            break;
#else
            continue;
#endif
        }
        case Renderers::Flatland: {
#ifdef RENDERER_FLATLAND
            Render::currentRenderer = Renderers::Flatland;
            globalRenderer = new Renderer_Flatland;
            break;
#else
            continue;
#endif
        }
        default: {
            continue;
        }
        }

        if (globalRenderer == nullptr) {
            Log::logError(std::string(RendererNames[i]) + " failed to init.");
            delete globalRenderer;
            globalRenderer = nullptr;
            continue;
        } else if (globalRenderer->error.has_value()) {
            Log::logError(std::string(RendererNames[i]) + " failed to init: " + globalRenderer->error.value());
            delete globalRenderer;
            globalRenderer = nullptr;
            continue;
        } else break;
    }

    return (globalRenderer != nullptr);
}

void Render::deInit() {
    delete globalRenderer;
}

bool Render::initPen() {
    if (globalRenderer)
        return globalRenderer->initPen();
    return false;
}

void Render::setRenderTarget(void *renderTarget, int width, int height) {
    if (globalRenderer)
        globalRenderer->setRenderTarget(renderTarget, width, height);
}

void Render::clearRenderTarget() {
    if (globalRenderer)
        globalRenderer->clearRenderTarget();
}

bool Render::createSpeechManager() {
    if (globalRenderer)
        return globalRenderer->createSpeechManager();
    return false;
}

SpeechManager *Render::getSpeechManager() {
    if (globalRenderer)
        return globalRenderer->getSpeechManager();
    return nullptr;
}

void Render::destroySpeechManager() {
    if (globalRenderer)
        globalRenderer->destroySpeechManager();
}

void Render::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (globalRenderer)
        globalRenderer->beginFrame(screen, colorR, colorG, colorB);
}

void Render::endFrame(bool shouldFlush) {
    if (globalRenderer)
        globalRenderer->endFrame(shouldFlush);
}

int Render::getWidth() {
    if (globalRenderer)
        return globalRenderer->getWidth();
    return 0;
}

int Render::getHeight() {
    if (globalRenderer)
        return globalRenderer->getHeight();
    return 0;
}

int Render::getScreenWidth() {
    if (globalRenderer && globalRenderer->window)
        return globalRenderer->window->getScreenWidth();
    return getWidth();
}

int Render::getScreenHeight() {
    if (globalRenderer && globalRenderer->window)
        return globalRenderer->window->getScreenHeight();
    return getHeight();
}

void Render::setWindowTitle(const std::string &title) {
    if (globalRenderer && globalRenderer->window)
        globalRenderer->window->setTitle(title);
}

float Render::getPixelDensity() {
    if (globalRenderer)
        return globalRenderer->getPixelDensity();
    return 1.0f;
}

void Render::renderSprites() {
    if (globalRenderer)
        globalRenderer->renderSprites();
}

void Render::renderPenLayer() {
    if (globalRenderer)
        globalRenderer->renderPenLayer();
}

void Render::renderVirtualCursor() {
    if (!globalRenderer) return;
    const VirtualCursor cursor = getVirtualCursor(globalRenderer->getWidth(), globalRenderer->getHeight());
    if (!cursor.visible) return;
    globalRenderer->drawBox(cursor.outer, cursor.outer, cursor.x, cursor.y, 0, 0, 0, 255);
    globalRenderer->drawBox(cursor.inner, cursor.inner, cursor.x, cursor.y, 255, 255, 255, 255);
}

void Render::renderTouchControls() {
    TouchControls::render();
}

void Render::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (globalRenderer)
        globalRenderer->drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
}

void Render::drawRoundedBox(int w, int h, int x, int y, int radius, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    drawRoundedBox(w, h, x, y, CornerRadii::all(radius), colorR, colorG, colorB, colorA);
}

void Render::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (globalRenderer)
        globalRenderer->drawRoundedBox(w, h, x, y, radii, colorR, colorG, colorB, colorA);
}

std::vector<Render::Point2f> Render::roundedBoxOutline(int w, int h, int x, int y, const CornerRadii &radii, int cornerSegments) {
    std::vector<Point2f> outline;
    if (w <= 0 || h <= 0) return outline;

    float rTL = static_cast<float>(std::max(0, radii.topLeft));
    float rTR = static_cast<float>(std::max(0, radii.topRight));
    float rBR = static_cast<float>(std::max(0, radii.bottomRight));
    float rBL = static_cast<float>(std::max(0, radii.bottomLeft));

    float scale = 1.0f;
    if (rTL + rTR > w) scale = std::min(scale, static_cast<float>(w) / (rTL + rTR));
    if (rBL + rBR > w) scale = std::min(scale, static_cast<float>(w) / (rBL + rBR));
    if (rTL + rBL > h) scale = std::min(scale, static_cast<float>(h) / (rTL + rBL));
    if (rTR + rBR > h) scale = std::min(scale, static_cast<float>(h) / (rTR + rBR));

    rTL *= scale;
    rTR *= scale;
    rBR *= scale;
    rBL *= scale;

    const float left = static_cast<float>(x - w / 2), right = left + static_cast<float>(w);
    const float top = static_cast<float>(y - h / 2), bottom = top + static_cast<float>(h);

    outline.reserve((cornerSegments + 1) * 4);

    auto addCorner = [&](float cornerX, float cornerY, float cx, float cy, float r, float startAngle) {
        if (r <= 0.0f) {
            outline.push_back({cornerX, cornerY});
            return;
        }
        for (int i = 0; i <= cornerSegments; ++i) {
            const float a = startAngle + (static_cast<float>(M_PI) / 2.0f) * (i / static_cast<float>(cornerSegments));
            outline.push_back({cx + std::cos(a) * r, cy + std::sin(a) * r});
        }
    };

    addCorner(right, top, right - rTR, top + rTR, rTR, -static_cast<float>(M_PI) / 2.0f);
    addCorner(right, bottom, right - rBR, bottom - rBR, rBR, 0.0f);
    addCorner(left, bottom, left + rBL, bottom - rBL, rBL, static_cast<float>(M_PI) / 2.0f);
    addCorner(left, top, left + rTL, top + rTL, rTL, static_cast<float>(M_PI));

    return outline;
}

void Render::setClip(int x, int y, int w, int h) {
    if (globalRenderer)
        globalRenderer->setClip(x, y, w, h);
}

void Render::clearClip() {
    if (globalRenderer)
        globalRenderer->clearClip();
}

bool Render::appShouldRun() {
    if (globalRenderer)
        return globalRenderer->appShouldRun();
    return true; // probably
}

static bool penInvisible(const Sprite *sprite) {
    return sprite->penData.color.transparency >= 100;
}

void Render::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    if (globalRenderer && !penInvisible(sprite))
        globalRenderer->penMoveFast(x1, y1, x2, y2, sprite);
}

void Render::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    if (globalRenderer && !penInvisible(sprite))
        globalRenderer->penMoveAccurate(x1, y1, x2, y2, sprite);
}

void Render::penDotFast(Sprite *sprite) {
    if (globalRenderer && !penInvisible(sprite))
        globalRenderer->penDotFast(sprite);
}

void Render::penDotAccurate(Sprite *sprite) {
    if (globalRenderer && !penInvisible(sprite))
        globalRenderer->penDotAccurate(sprite);
}

void Render::penStamp(Sprite *sprite) {
    if (globalRenderer)
        globalRenderer->penStamp(sprite);
}

void Render::penClear() {
    if (globalRenderer)
        globalRenderer->penClear();
}

void Render::cleanupPen() {
    if (globalRenderer)
        globalRenderer->cleanupPen();
}

namespace {
#if defined(__PC__)
constexpr float monitorCornerRadiusFactor = 3.0f;

void drawMonitorBox(float w, float h, float x, float y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    const int radius = static_cast<int>(monitorCornerRadiusFactor * Render::renderScale);
    Render::drawRoundedBox(static_cast<int>(w), static_cast<int>(h), static_cast<int>(x), static_cast<int>(y), radius, r, g, b, a);
}
#else
void drawMonitorBox(float w, float h, float x, float y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    Render::drawBox(static_cast<int>(w), static_cast<int>(h), static_cast<int>(x), static_cast<int>(y), r, g, b, a);
}
#endif
} // namespace

void Render::calculateRenderPosition(Sprite *sprite, const bool isSVG) {
    constexpr float degToRad = 3.14159265358979f / 180.0f;

    const int screenWidth = getWidth();
    const int screenHeight = getHeight();
    const Costume &costume = sprite->costumes[sprite->currentCostume];
    RenderInfo &info = sprite->renderInfo;

    // If the window size changed, or if the sprite changed costumes
    if (info.forceUpdate || sprite->currentCostume != info.oldCostumeID) {
        info.oldX = -999999.0f;
        info.oldY = -999999.0f;
        info.oldRotation = -999999.0f;
        info.oldSize = -999999.0f;
        info.oldCostumeID = sprite->currentCostume;
        info.forceUpdate = false;
    }

    const bool halfQualityBitmap = Scratch::bitmapHalfQuality && !isSVG && costume.bitmapResolution == 2;
    const float size = static_cast<float>(sprite->size);

    if (size != info.oldSize) {
        info.oldSize = size;
        info.oldRotation = -999999.0f;
        info.oldX = -999999.0f;
        info.oldY = -999999.0f;
        info.renderScaleX = (size * 0.01f) / costume.bitmapResolution;

        if (renderMode != BOTH_SCREENS && screenHeight != Scratch::projectHeight) {
            const float scale = std::min(static_cast<float>(screenWidth) / Scratch::projectWidth,
                                         static_cast<float>(screenHeight) / Scratch::projectHeight);
            info.renderScaleX *= scale;
        }
        if (halfQualityBitmap) info.renderScaleX *= 2.0f;
        info.renderScaleY = info.renderScaleX;
    }

    const float rotation = static_cast<float>(sprite->rotation);
    if (rotation != info.oldRotation || static_cast<int>(sprite->rotationStyle) != info.oldRotationStyle) {
        info.oldRotation = rotation;
        info.oldRotationStyle = static_cast<int>(sprite->rotationStyle);
        info.oldSize = -999999.0f;
        info.oldX = -999999.0f;
        info.oldY = -999999.0f;
        if (sprite->rotationStyle == sprite->ALL_AROUND) {
            info.renderRotation = (rotation - 90.0f) * degToRad;
            Math::sinCos(info.renderRotation, info.rotSin, info.rotCos);
        } else {
            info.renderRotation = 0.0f;
            info.rotSin = 0.0f;
            info.rotCos = 1.0f;
        }
    }

    const float xPos = static_cast<float>(sprite->xPosition);
    const float yPos = static_cast<float>(sprite->yPosition);
    if (xPos != info.oldX || yPos != info.oldY) {
        info.oldX = xPos;
        info.oldY = yPos;

        const bool subpixel = Scratch::hqpen || Interpolation::enabled();
        float spriteX = subpixel ? xPos : std::round(xPos);
        float spriteY = subpixel ? yPos : std::round(yPos);

        const float rotCenterX = costume.rotationCenterX * 2.0f;
        const float rotCenterY = costume.rotationCenterY * 2.0f;

        const float costumeW = sprite->spriteWidthExact > 0.0f ? sprite->spriteWidthExact : static_cast<float>(sprite->spriteWidth);
        const float costumeH = sprite->spriteHeightExact > 0.0f ? sprite->spriteHeightExact : static_cast<float>(sprite->spriteHeight);

        if (costumeW - rotCenterX != 0.0f || costumeH - rotCenterY != 0.0f) {
            float offsetX = (costumeW - rotCenterX) * 0.5f;
            float offsetY = (costumeH - rotCenterY) * 0.5f;

            if (sprite->rotationStyle == sprite->LEFT_RIGHT && rotation < 0.0f) offsetX = -offsetX;

            // Offset based on size
            float scale = (size * 0.01f) / costume.bitmapResolution;
            if (halfQualityBitmap) scale *= 2.0f;

            offsetX *= scale * (static_cast<float>(sprite->stretchX) * 0.01f);
            offsetY *= scale * (static_cast<float>(sprite->stretchY) * 0.01f);

            // Offset based on rotation (cached trig)
            if (info.renderRotation != 0.0f) {
                const float rotX = offsetX * info.rotCos - offsetY * info.rotSin;
                const float rotY = offsetX * info.rotSin + offsetY * info.rotCos;
                offsetX = rotX;
                offsetY = rotY;
            }

            spriteX += offsetX;
            spriteY -= offsetY;
        }

        const float halfW = static_cast<float>(screenWidth) * 0.5f;
        const float halfH = static_cast<float>(screenHeight) * 0.5f;
        if (renderMode != BOTH_SCREENS && (screenWidth != Scratch::projectWidth || screenHeight != Scratch::projectHeight)) {
            info.renderX = (spriteX * renderScale) + halfW;
            info.renderY = (-spriteY * renderScale) + halfH;
        } else {
            info.renderX = spriteX + halfW;
            info.renderY = -spriteY + halfH;
        }
    }
}

void Render::setRenderScale() {
    const int screenWidth = getWidth();
    const int screenHeight = getHeight();
    renderScale = std::min(static_cast<float>(screenWidth) / Scratch::projectWidth,
                           static_cast<float>(screenHeight) / Scratch::projectHeight);
    if (renderMode == BOTH_SCREENS) renderScale = 1.0f;
    if (renderMode == BOTH_SCREENS || Scratch::hqpen || Interpolation::enabled()) PixelSnap::setGrid(1.0f, 0.0f, 0.0f);
    else PixelSnap::setGrid(renderScale, screenWidth * 0.5f, screenHeight * 0.5f);
    forceUpdateSpritePosition();
}

void Render::resizeSVGs() {
    if (Scratch::highQualitySvgs)
        for (auto &sprite : Scratch::sprites) {
            resizeSVGs(sprite);
        }
}

void Render::resizeSVGs(Sprite *sprite) {
    const int screenWidth = getWidth();
    const int screenHeight = getHeight();

    if (sprite->currentCostume < 0 || static_cast<size_t>(sprite->currentCostume) >= sprite->costumes.size()) return;
    Costume &costume = sprite->costumes[sprite->currentCostume];

    auto imgFind = Scratch::costumeImages.find(costume.fullName);
    if (imgFind == Scratch::costumeImages.end()) return;

    float scale = sprite->size / 100;
    scale *= std::min(static_cast<float>(screenWidth) / Scratch::projectWidth, static_cast<float>(screenHeight) / Scratch::projectHeight);

    const float oldScale = imgFind->second->getScale();

    auto potentialError = imgFind->second->resizeSVG(scale);
    if (!potentialError.has_value()) Log::logWarning("Error resizing SVG: " + costume.id);

    if (imgFind->second->getScale() != oldScale) {
        costume.collisionMask = nullptr;
    }
}

void Render::forceUpdateSpritePosition() {
    for (auto &sprite : Scratch::sprites) {
        sprite->renderInfo.forceUpdate = true;
    }
}

bool Render::checkFramerate() {
    static Timer frameTimer;
    int frameDuration = 1000 / Scratch::FPS;
    return frameTimer.hasElapsedAndRestart(frameDuration);
}

std::string Render::getVariableValueString(Value value) {
    if (value.isDouble()) {
        return Math::toString(std::round(value.get<double>() * 1e6) / 1e6); // js Number(value.toFixed(6))
    } else if (value.isUndefined()) {
        return ""; // Scratch keeps the original value, leave blank for now
    } else {
        return value.get<std::string>();
    }
}

std::string Render::getListValueString(Value value) {
    if (value.isUndefined()) {
        return ""; // Scratch crashes, TurboWarp shows empty string
    } else {
        return value.asString();
    }
}

ColorRGBA Render::getMonitorValueColor(const std::string &opcode) {
    if (opcode.substr(0, 5) == "data_")
        return {.r = 255, .g = 140, .b = 26, .a = 255};
    else if (opcode.substr(0, 8) == "sensing_")
        return {.r = 92, .g = 177, .b = 214, .a = 255};
    else if (opcode.substr(0, 7) == "motion_")
        return {.r = 76, .g = 151, .b = 255, .a = 255};
    else if (opcode.substr(0, 6) == "looks_")
        return {.r = 153, .g = 102, .b = 255, .a = 255};
    else if (opcode.substr(0, 6) == "sound_")
        return {.r = 207, .g = 99, .b = 207, .a = 255};
    else return {.r = 255, .g = 140, .b = 26, .a = 255};
}
