#include "renderer_playdate.hpp"
#include "gfx_playdate.hpp"
#include "image_playdate.hpp"
#include "window.hpp"
#include <algorithm>
#include <cmath>
#include <log.hpp>
#include <menuManager.hpp>
#include <playdate.hpp>
#include <runtime.hpp>
#include <runtime/color.hpp>

Renderer_Playdate::Renderer_Playdate() {
    window = createWindow(Playdate::ScreenWidth, Playdate::ScreenHeight, "Scratch Everywhere!", WindowingBackends::Playdate);
}

Renderer_Playdate::~Renderer_Playdate() {
    cleanupPen();
}

void Renderer_Playdate::getStageRect(int &x, int &y, int &w, int &h) {
    const float scale = std::min(static_cast<float>(getWidth()) / Scratch::projectWidth,
                                 static_cast<float>(getHeight()) / Scratch::projectHeight);
    w = std::min(getWidth(), static_cast<int>(std::lround(Scratch::projectWidth * scale)));
    h = std::min(getHeight(), static_cast<int>(std::lround(Scratch::projectHeight * scale)));
    x = (getWidth() - w) / 2;
    y = (getHeight() - h) / 2;
}

bool Renderer_Playdate::initPen() {
    if (penBitmap) return true;

    penScale = std::min(static_cast<double>(getWidth()) / Scratch::projectWidth,
                        static_cast<double>(getHeight()) / Scratch::projectHeight);
    penWidth = std::max(1, static_cast<int>(std::lround(Scratch::projectWidth * penScale)));
    penHeight = std::max(1, static_cast<int>(std::lround(Scratch::projectHeight * penScale)));

    penBitmap = se_pd->graphics->newBitmap(penWidth, penHeight, kColorClear);
    if (!penBitmap) {
        Log::logError("Could not allocate the pen layer");
        return false;
    }
    return true;
}

void Renderer_Playdate::cleanupPen() {
    if (penBitmap) {
        se_pd->graphics->freeBitmap(penBitmap);
        penBitmap = nullptr;
    }
}

void Renderer_Playdate::setRenderTarget(void *renderTarget, int width, int height) {
}

void Renderer_Playdate::clearRenderTarget() {
}

bool Renderer_Playdate::createSpeechManager() {
    return true;
}

SpeechManager *Renderer_Playdate::getSpeechManager() {
    return nullptr;
}

void Renderer_Playdate::destroySpeechManager() {
}

void Renderer_Playdate::beginFrame(int screen, int colorR, int colorG, int colorB) {
    hasFrameBegan = true;
    const auto *gfx = se_pd->graphics;
    gfx->clearClipRect();
    gfx->setDrawMode(kDrawModeCopy);
    gfx->clear(PlaydateGfx::color(colorR, colorG, colorB, 255));
}

void Renderer_Playdate::endFrame(bool shouldFlush) {
    hasFrameBegan = false;
    se_pd->graphics->clearClipRect();
    Playdate::drawKeyboardOverlay();
    Playdate::displayDirty = true;
}

int Renderer_Playdate::getWidth() {
    return Playdate::ScreenWidth;
}

int Renderer_Playdate::getHeight() {
    return Playdate::ScreenHeight;
}

float Renderer_Playdate::getPixelDensity() {
    return 1.0f;
}

void Renderer_Playdate::drawBlackBars() {
    int x, y, w, h;
    getStageRect(x, y, w, h);
    const auto *gfx = se_pd->graphics;
    gfx->clearClipRect();
    if (x > 0) {
        gfx->fillRect(0, 0, x, getHeight(), PlaydateGfx::black);
        gfx->fillRect(x + w, 0, getWidth() - x - w, getHeight(), PlaydateGfx::black);
    }
    if (y > 0) {
        gfx->fillRect(0, 0, getWidth(), y, PlaydateGfx::black);
        gfx->fillRect(0, y + h, getWidth(), getHeight() - y - h, PlaydateGfx::black);
    }
}

void Renderer_Playdate::renderSprites() {
    this->beginFrame(0, 255, 255, 255);

    int stageX, stageY, stageW, stageH;
    getStageRect(stageX, stageY, stageW, stageH);
    se_pd->graphics->setClipRect(stageX, stageY, stageW, stageH);

    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *currentSprite = *it;

        Image *image = currentSprite->currentCostumeImage;
        if (image) {
            const bool isSVG = currentSprite->costumes[currentSprite->currentCostume].isSVG;
            Render::calculateRenderPosition(currentSprite, isSVG);
            if (currentSprite->visible) {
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
        }

        if (currentSprite->isStage) renderPenLayer();
    }

    drawBlackBars();
    MenuManager::render();
    this->endFrame(true);
}

void Renderer_Playdate::renderPenLayer() {
    if (!penBitmap) return;
    int x, y, w, h;
    getStageRect(x, y, w, h);
    se_pd->graphics->drawBitmap(penBitmap, x, y, kBitmapUnflipped);
}

void Renderer_Playdate::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (colorA == 0 || w <= 0 || h <= 0) return;
    se_pd->graphics->fillRect(x - w / 2, y - h / 2, w, h, PlaydateGfx::color(colorR, colorG, colorB, colorA));
}

void Renderer_Playdate::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (colorA == 0 || w <= 0 || h <= 0) return;
    PlaydateGfx::fillRoundedRect(x - w / 2, y - h / 2, w, h, radii, PlaydateGfx::color(colorR, colorG, colorB, colorA));
}

void Renderer_Playdate::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (colorA == 0 || w <= 0 || h <= 0) return;

    const float rad = angleDeg * 3.14159265358979f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = w / 2.0f, hh = h / 2.0f;
    const float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};

    int points[8];
    for (int i = 0; i < 4; i++) {
        points[i * 2] = x + static_cast<int>(std::lround(corners[i][0] * c - corners[i][1] * s));
        points[i * 2 + 1] = y + static_cast<int>(std::lround(corners[i][0] * s + corners[i][1] * c));
    }
    se_pd->graphics->fillPolygon(4, points, PlaydateGfx::color(colorR, colorG, colorB, colorA), kPolygonFillNonZero);
}

void Renderer_Playdate::setClip(int x, int y, int w, int h) {
    se_pd->graphics->setClipRect(x, y, std::max(0, w), std::max(0, h));
}

void Renderer_Playdate::clearClip() {
    se_pd->graphics->clearClipRect();
}

bool Renderer_Playdate::appShouldRun() {
    return Playdate::appRunning;
}

void Renderer_Playdate::penLine(double x1, double y1, double x2, double y2, Sprite *sprite) {
    if (!penBitmap) return;
    const ColorRGBA rgb = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = static_cast<uint8_t>(std::clamp((100.0 - sprite->penData.color.transparency) / 100.0 * 255.0, 0.0, 255.0));
    if (alpha == 0) return;

    const auto *gfx = se_pd->graphics;
    gfx->pushContext(penBitmap);
    gfx->setLineCapStyle(kLineCapStyleRound);
    gfx->drawLine(static_cast<int>(std::lround(x1 * penScale + penWidth / 2.0)), static_cast<int>(std::lround(-y1 * penScale + penHeight / 2.0)),
                  static_cast<int>(std::lround(x2 * penScale + penWidth / 2.0)), static_cast<int>(std::lround(-y2 * penScale + penHeight / 2.0)),
                  std::max(1, static_cast<int>(std::lround(sprite->penData.size * penScale))),
                  PlaydateGfx::color(rgb.r, rgb.g, rgb.b, alpha));
    gfx->popContext();
}

void Renderer_Playdate::penDot(Sprite *sprite) {
    if (!penBitmap) return;
    const ColorRGBA rgb = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = static_cast<uint8_t>(std::clamp((100.0 - sprite->penData.color.transparency) / 100.0 * 255.0, 0.0, 255.0));
    if (alpha == 0) return;

    const auto *gfx = se_pd->graphics;
    const int diameter = std::max(1, static_cast<int>(std::lround(sprite->penData.size * penScale)));
    const int cx = static_cast<int>(std::lround(sprite->xPosition * penScale + penWidth / 2.0));
    const int cy = static_cast<int>(std::lround(-sprite->yPosition * penScale + penHeight / 2.0));
    const LCDColor color = PlaydateGfx::color(rgb.r, rgb.g, rgb.b, alpha);

    gfx->pushContext(penBitmap);
    if (diameter <= 2) gfx->fillRect(cx - diameter / 2, cy - diameter / 2, diameter, diameter, color);
    else gfx->fillEllipse(cx - diameter / 2, cy - diameter / 2, diameter, diameter, 0, 0, color);
    gfx->popContext();
}

void Renderer_Playdate::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    penLine(x1, y1, x2, y2, sprite);
}

void Renderer_Playdate::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    penLine(x1, y1, x2, y2, sprite);
}

void Renderer_Playdate::penDotFast(Sprite *sprite) {
    penDot(sprite);
}

void Renderer_Playdate::penDotAccurate(Sprite *sprite) {
    penDot(sprite);
}

void Renderer_Playdate::penStamp(Sprite *sprite) {
    Image *image = sprite->currentCostumeImage;
    if (!image || !penBitmap) return;

    const Costume &costume = sprite->costumes[sprite->currentCostume];
    Render::calculateRenderPosition(sprite, costume.isSVG);

    int stageX, stageY, stageW, stageH;
    getStageRect(stageX, stageY, stageW, stageH);

    ImageRenderParams params;
    params.centered = true;
    params.x = sprite->renderInfo.renderX - stageX;
    params.y = sprite->renderInfo.renderY - stageY;
    params.rotation = sprite->renderInfo.renderRotation;
    params.scale = sprite->renderInfo.renderScaleY;
    params.stretchX = std::abs(sprite->stretchX) * 0.01f;
    params.stretchY = std::abs(sprite->stretchY) * 0.01f;
    params.flip = (sprite->rotationStyle == sprite->LEFT_RIGHT && sprite->rotation < 0);
    params.opacity = 1.0f - (std::clamp(sprite->ghostEffect, 0.0f, 100.0f) * 0.01f);
    params.brightness = sprite->brightnessEffect;

    se_pd->graphics->pushContext(penBitmap);
    image->render(params);
    se_pd->graphics->popContext();
}

void Renderer_Playdate::penClear() {
    if (!penBitmap) return;
    se_pd->graphics->freeBitmap(penBitmap);
    penBitmap = se_pd->graphics->newBitmap(penWidth, penHeight, kColorClear);
}
