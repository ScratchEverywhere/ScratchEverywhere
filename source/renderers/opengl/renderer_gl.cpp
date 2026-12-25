#include "renderer_gl.hpp"
#include "speech_manager_gl.hpp"
#include <image_gl.hpp>
#include <log.hpp>
#include <menuManager.hpp>
#include <window.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <color.hpp>
#include <cstdlib>
#include <downloader.hpp>
#include <image.hpp>
#include <math.hpp>
#include <runtime.hpp>
#include <string>
#include <text.hpp>
#include <types.hpp>
#include <unordered_map>
#include <unzip.hpp>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static unsigned int penTexture = 0;
static int penWidth = 0;
static int penHeight = 0;

static std::vector<uint8_t> penColorPixels;
static bool penColorStale = true;

namespace {
void drawCircle(float x, float y, float radius, ColorRGBA color, uint8_t alpha) {
    int segments = 20;
    glBegin(GL_TRIANGLE_FAN);
    glColor4ub((uint8_t)color.r, (uint8_t)color.g, (uint8_t)color.b, alpha);
    glVertex2f(x, y);
    static const std::vector<std::pair<float, float>> unit = [segments] {
        std::vector<std::pair<float, float>> table;
        for (int i = 0; i <= segments; i++) {
            float angle = i * 2.0f * M_PI / segments;
            table.emplace_back(std::cos(angle), std::sin(angle));
        }
        return table;
    }();
    for (int i = 0; i <= segments; i++) {
        glVertex2f(x + unit[i].first * radius, y + unit[i].second * radius);
    }
    glEnd();
}

void preparePenDrawing() {
    glPushAttrib(GL_VIEWPORT_BIT | GL_COLOR_BUFFER_BIT | GL_ENABLE_BIT | GL_TEXTURE_BIT);

    glViewport(0, 0, penWidth, penHeight);
    glScissor(0, 0, penWidth, penHeight);
    glEnable(GL_SCISSOR_TEST);

    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0, penWidth, penHeight, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, penTexture);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);

    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 1.0f);
    glVertex2f(0.0f, 0.0f);
    glTexCoord2f(1.0f, 1.0f);
    glVertex2f(penWidth, 0.0f);
    glTexCoord2f(1.0f, 0.0f);
    glVertex2f(penWidth, penHeight);
    glTexCoord2f(0.0f, 0.0f);
    glVertex2f(0.0f, penHeight);
    glEnd();
}

void finishPenDrawing() {
    penColorStale = true;
    glBindTexture(GL_TEXTURE_2D, penTexture);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, penWidth, penHeight);

    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);

    glPopAttrib();
}

void drawBlackBars(int screenWidth, int screenHeight) {
    float screenAspect = static_cast<float>(screenWidth) / screenHeight;
    float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;

    glDisable(GL_TEXTURE_2D);
    glColor4ub(0, 0, 0, 255);

    if (screenAspect > projectAspect) {
        // Screen is wider than project, vertical bars
        float scale = static_cast<float>(screenHeight) / Scratch::projectHeight;
        float scaledProjectWidth = Scratch::projectWidth * scale;
        float barWidth = (screenWidth - scaledProjectWidth) / 2.0f;

        // Left bar
        glBegin(GL_QUADS);
        glVertex2f(0, 0);
        glVertex2f(barWidth, 0);
        glVertex2f(barWidth, (float)screenHeight);
        glVertex2f(0, (float)screenHeight);
        glEnd();

        // Right bar
        glBegin(GL_QUADS);
        glVertex2f(screenWidth - barWidth, 0);
        glVertex2f((float)screenWidth, 0);
        glVertex2f((float)screenWidth, (float)screenHeight);
        glVertex2f(screenWidth - barWidth, (float)screenHeight);
        glEnd();
    } else if (screenAspect < projectAspect) {
        // Screen is taller than project, horizontal bars
        float scale = static_cast<float>(screenWidth) / Scratch::projectWidth;
        float scaledProjectHeight = Scratch::projectHeight * scale;
        float barHeight = (screenHeight - scaledProjectHeight) / 2.0f;

        // Top bar
        glBegin(GL_QUADS);
        glVertex2f(0, 0);
        glVertex2f((float)screenWidth, 0);
        glVertex2f((float)screenWidth, barHeight);
        glVertex2f(0, barHeight);
        glEnd();

        // Bottom bar
        glBegin(GL_QUADS);
        glVertex2f(0, screenHeight - barHeight);
        glVertex2f((float)screenWidth, screenHeight - barHeight);
        glVertex2f((float)screenWidth, (float)screenHeight);
        glVertex2f(0, (float)screenHeight);
        glEnd();
    }
    glEnable(GL_TEXTURE_2D);
}
} // namespace

Renderer_GL::Renderer_GL() {
    window = createWindow(480, 360, "Scratch Everywhere!");

    if (window->error.has_value()) {
        error = "Failed to init window: " + window->error.value();
        delete window;
        window = nullptr;
        return;
    }

    glEnable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    glViewport(0, 0, getWidth(), getHeight());
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, getWidth(), getHeight(), 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    // Render::setRenderScale();
}

Renderer_GL::~Renderer_GL() {
    if (penTexture != 0) {
        glDeleteTextures(1, &penTexture);
        penTexture = 0;
    }

    // SoundPlayer::deinit();
    TextObject::cleanupText();

    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }

    if (window) {
        window->cleanup();
        delete window;
        window = nullptr;
    }
}

void Renderer_GL::setRenderTarget(void *renderTarget, int width, int height) {
    Log::logWarning("Renderer_GL::setRenderTarget is not supported by the legacy OpenGL renderer");
}

void Renderer_GL::clearRenderTarget() {}

bool Renderer_GL::createSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerGL();
    return speechManager != nullptr;
}

void Renderer_GL::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

SpeechManager *Renderer_GL::getSpeechManager() {
    return speechManager;
}

int Renderer_GL::getWidth() {
    if (window) return window->getWidth();
    return 480;
}

int Renderer_GL::getHeight() {
    if (window) return window->getHeight();
    return 360;
}

float Renderer_GL::getPixelDensity() {
    if (window) return window->getPixelDensity();
    return 1.0f;
}

bool Renderer_GL::initPen() {
    if (penTexture != 0) return true;

    if (Scratch::hqpen) {
        if (Scratch::projectWidth / static_cast<double>(getWidth()) < Scratch::projectHeight / static_cast<double>(getHeight())) {
            penWidth = Scratch::projectWidth * (getHeight() / static_cast<double>(Scratch::projectHeight));
            penHeight = getHeight();
        } else {
            penWidth = getWidth();
            penHeight = Scratch::projectHeight * (getWidth() / static_cast<double>(Scratch::projectWidth));
        }
    } else {
        penWidth = Scratch::projectWidth;
        penHeight = Scratch::projectHeight;
    }

    penColorStale = true;
    glGenTextures(1, &penTexture);
    glBindTexture(GL_TEXTURE_2D, penTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    std::vector<uint8_t> emptyData(penWidth * penHeight * 4, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, penWidth, penHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, emptyData.data());

    return true;
}

void Renderer_GL::penClear() {
    if (penTexture == 0) return;
    penColorStale = true;
    std::vector<uint8_t> emptyData(penWidth * penHeight * 4, 0);
    glBindTexture(GL_TEXTURE_2D, penTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, penWidth, penHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, emptyData.data());
}

void Renderer_GL::cleanupPen() {
    if (penTexture != 0) {
        glDeleteTextures(1, &penTexture);
        penTexture = 0;
    }
}

size_t Renderer_GL::penColorBytes() const { return penColorPixels.capacity(); }
void Renderer_GL::releasePenColor() { std::vector<uint8_t>().swap(penColorPixels); }

void Renderer_GL::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    if (penTexture == 0) {
        penColorPixels.clear();
        return;
    }
    if (!penColorStale && !penColorPixels.empty()) return;
    penColorStale = false;

    penColorPixels.resize(static_cast<size_t>(penWidth) * penHeight * 4);
    glPushAttrib(GL_TEXTURE_BIT | GL_CLIENT_PIXEL_STORE_BIT);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, penTexture);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, penColorPixels.data());
    glPopAttrib();
}

bool Renderer_GL::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    if (penColorPixels.empty()) return false;
    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    const int px = static_cast<int>(std::floor(x * scale + penWidth / 2.0));
    const int row = penHeight - 1 - static_cast<int>(std::floor(-y * scale + penHeight / 2.0));
    if (px < 0 || row < 0 || px >= penWidth || row >= penHeight) return false;

    const uint8_t *pixel = &penColorPixels[(static_cast<size_t>(row) * penWidth + px) * 4];
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    a = static_cast<uint8_t>(std::lround(std::sqrt(pixel[3] / 255.0) * 255.0));
    return a != 0;
}

void Renderer_GL::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    penMoveAccurate(x1, y1, x2, y2, sprite);
}

void Renderer_GL::penDotFast(Sprite *sprite) {
    penDotAccurate(sprite);
}

void Renderer_GL::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    uint8_t alpha = (uint8_t)((100.0f - sprite->penData.color.transparency) / 100.0f * 255.0f);

    preparePenDrawing();

    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));
    float px1 = (float)((x1 + penOffset) * scale + penWidth / 2.0f);
    float py1 = (float)(-(y1 + penOffset) * scale + penHeight / 2.0f);
    float px2 = (float)((x2 + penOffset) * scale + penWidth / 2.0f);
    float py2 = (float)(-(y2 + penOffset) * scale + penHeight / 2.0f);
    float radius = (float)((sprite->penData.size / 2.0f) * scale);

    glColor4ub((uint8_t)rgbColor.r, (uint8_t)rgbColor.g, (uint8_t)rgbColor.b, alpha);

    // Draw line quad
    float dx = px2 - px1;
    float dy = py2 - py1;
    float length = std::sqrt(dx * dx + dy * dy);
    if (length > 0) {
        float nx = -dy / length * radius;
        float ny = dx / length * radius;
        glBegin(GL_QUADS);
        glVertex2f(px1 + nx, py1 + ny);
        glVertex2f(px1 - nx, py1 - ny);
        glVertex2f(px2 - nx, py2 - ny);
        glVertex2f(px2 + nx, py2 + ny);
        glEnd();
    }

    // Draw caps
    drawCircle(px1, py1, radius, rgbColor, alpha);
    drawCircle(px2, py2, radius, rgbColor, alpha);

    finishPenDrawing();
}

void Renderer_GL::penDotAccurate(Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    uint8_t alpha = (uint8_t)((100.0f - sprite->penData.color.transparency) / 100.0f * 255.0f);

    preparePenDrawing();

    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));
    float px = (float)((sprite->xPosition + penOffset) * scale + penWidth / 2.0f);
    float py = (float)(-(sprite->yPosition + penOffset) * scale + penHeight / 2.0f);
    float radius = (float)((sprite->penData.size / 2.0f) * scale);

    drawCircle(px, py, radius, rgbColor, alpha);

    finishPenDrawing();
}

void Renderer_GL::penStamp(Sprite *sprite) {
    Image *image = sprite->currentCostumeImage;
    if (!image) return;

    Image_GL *glImage = reinterpret_cast<Image_GL *>(image);

    preparePenDrawing();
    glEnable(GL_TEXTURE_2D);

    glBindTexture(GL_TEXTURE_2D, glImage->textureID);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const bool isSVG = sprite->costumes[sprite->currentCostume].isSVG;
    Render::calculateRenderPosition(sprite, isSVG);

    auto cords = Scratch::screenToScratchCoords(sprite->renderInfo.renderX, sprite->renderInfo.renderY, getWidth(), getHeight());
    float penX = cords.first + Scratch::projectWidth / 2.0f;
    float penY = -cords.second + Scratch::projectHeight / 2.0f;

    const double scale = (penHeight / static_cast<double>(Scratch::projectHeight));
    if (Scratch::hqpen) {
        penX *= scale;
        penY *= scale;
    }

    float renderScale = Scratch::hqpen ? sprite->renderInfo.renderScaleY : sprite->size / 100.0f;

    ImageRenderParams params;
    params.centered = true;
    params.x = penX;
    params.y = penY;
    params.scale = renderScale;
    params.rotation = sprite->renderInfo.renderRotation;
    params.flip = (sprite->rotationStyle == sprite->LEFT_RIGHT && sprite->rotation < 0);
    params.opacity = 1.0f - (std::clamp(sprite->ghostEffect, 0.0f, 100.0f) * 0.01f);
    params.brightness = sprite->brightnessEffect;

    image->render(params);

    finishPenDrawing();
}

void Renderer_GL::beginFrame(int screen, int colorR, int colorG, int colorB) {
    if (!hasFrameBegan) {
        glViewport(0, 0, getWidth(), getHeight());
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0, getWidth(), getHeight(), 0, -1, 1);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();

        glClearColor(colorR / 255.0f, colorG / 255.0f, colorB / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        hasFrameBegan = true;
    }
}

void Renderer_GL::endFrame(bool shouldFlush) {
    if (window) window->swapBuffers();
    hasFrameBegan = false;
}

void Renderer_GL::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    glDisable(GL_TEXTURE_2D);
    glColor4ub(colorR, colorG, colorB, colorA);
    glBegin(GL_QUADS);
    glVertex2f(x - (w / 2.0f), y - (h / 2.0f));
    glVertex2f(x + (w / 2.0f), y - (h / 2.0f));
    glVertex2f(x + (w / 2.0f), y + (h / 2.0f));
    glVertex2f(x - (w / 2.0f), y + (h / 2.0f));
    glEnd();
    glEnable(GL_TEXTURE_2D);
}

void Renderer_GL::setEdgeSmoothing(bool enabled) {
#ifdef GL_MULTISAMPLE
    if (enabled) glEnable(GL_MULTISAMPLE);
    else glDisable(GL_MULTISAMPLE);
#else
    (void)enabled;
#endif
}

void Renderer_GL::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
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
    glDisable(GL_TEXTURE_2D);
    glColor4ub(colorR, colorG, colorB, colorA);
    glBegin(GL_QUADS);
    for (int i = 0; i < 4; ++i)
        glVertex2f(px[i], py[i]);
    glEnd();
    glEnable(GL_TEXTURE_2D);
}

void Renderer_GL::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    if (radii.isZero()) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
        return;
    }

    const auto outline = Render::roundedBoxOutline(w, h, x, y, radii);
    if (outline.size() < 3) return;

    glDisable(GL_TEXTURE_2D);
    glColor4ub(colorR, colorG, colorB, colorA);
    glBegin(GL_TRIANGLE_FAN);
    for (const auto &pt : outline) {
        glVertex2f(pt.x, pt.y);
    }
    glEnd();
    glEnable(GL_TEXTURE_2D);
}

void Renderer_GL::setClip(int x, int y, int w, int h) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, getHeight() - (y + h), w, h);
}

void Renderer_GL::clearClip() {
    glDisable(GL_SCISSOR_TEST);
}

void Renderer_GL::renderPenLayer() {
    if (penTexture == 0) return;

    float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;
    float windowAspect = static_cast<float>(getWidth()) / getHeight();

    float drawW, drawH, drawX, drawY;

    if (windowAspect > projectAspect) {
        drawH = (float)getHeight();
        drawW = drawH * projectAspect;
        drawX = (getWidth() - drawW) / 2.0f;
        drawY = 0;
    } else {
        drawW = (float)getWidth();
        drawH = drawW / projectAspect;
        drawX = 0;
        drawY = (getHeight() - drawH) / 2.0f;
    }

    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, penTexture);
    const GLint penFilter = drawW < static_cast<float>(penWidth) ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, penFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, penFilter);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);

    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 1.0f);
    glVertex2f(drawX, drawY);
    glTexCoord2f(1.0f, 1.0f);
    glVertex2f(drawX + drawW, drawY);
    glTexCoord2f(1.0f, 0.0f);
    glVertex2f(drawX + drawW, drawY + drawH);
    glTexCoord2f(0.0f, 0.0f);
    glVertex2f(drawX, drawY + drawH);
    glEnd();
}

void Renderer_GL::renderSprites() {
    glViewport(0, 0, getWidth(), getHeight());
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, getWidth(), getHeight(), 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glEnable(GL_TEXTURE_2D);

    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *currentSprite = *it;

        Image *image = currentSprite->currentCostumeImage;
        if (image) {
            Image_GL *glImage = reinterpret_cast<Image_GL *>(image);
            glBindTexture(GL_TEXTURE_2D, glImage->textureID);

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

    drawBlackBars(getWidth(), getHeight());
    MenuManager::render();
    Render::renderTouchControls();

    endFrame(true);
}

bool Renderer_GL::appShouldRun() {
    if (OS::toExit) return false;
    if (window) {
        window->pollEvents();

        static int lastW = 0, lastH = 0;
        int currentW = window->getWidth();
        int currentH = window->getHeight();

        if (lastW != currentW || lastH != currentH) {
            lastW = currentW;
            lastH = currentH;

            if (Scratch::hqpen) {
                // Recreate pen texture
                glDeleteTextures(1, &penTexture);
                penTexture = 0;
                initPen();
            }
        }

        return !window->shouldClose();
    }
    return false;
}
