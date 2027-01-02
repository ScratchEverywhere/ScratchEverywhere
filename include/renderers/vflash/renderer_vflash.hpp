#pragma once
#include "nonstd/expected.hpp"
#include <SDL.h>
#include <renderer.hpp>
#include <se_export.hpp>

class SE_EXPORT Renderer_VFlash : public Renderer {
  public:
    SDL_Renderer *Sdlrenderer = nullptr;
    bool loadingStageBackdrop = false;
    SDL_Texture *stageBackdropTexture = nullptr;
    std::string activeStageBackdropId;
    uint32_t activeStageBackdropVersion = 0;
    void setLoadingStageBackdrop(bool loading) override { loadingStageBackdrop = loading; }

    Renderer_VFlash();
    ~Renderer_VFlash() override;

    bool initPen() override;

    void setRenderTarget(void *renderTarget, int width, int height) override;
    void clearRenderTarget() override;

    bool createSpeechManager() override;
    SpeechManager *getSpeechManager() override;
    void destroySpeechManager() override;

    void beginFrame(int screen, int colorR, int colorG, int colorB) override;
    void endFrame(bool shouldFlush = true) override;

    int getWidth() override;
    int getHeight() override;
    float getPixelDensity() override;

    void renderSprites() override;
    void renderPenLayer() override;

    void drawBox(int w, int h, int x, int y, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;
    void drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;
    void drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;

    void setClip(int x, int y, int w, int h) override;
    void clearClip() override;

    bool appShouldRun() override;

    void penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) override;
    void penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) override;
    void penDotFast(Sprite *sprite) override;
    void penDotAccurate(Sprite *sprite) override;
    void penStamp(Sprite *sprite) override;
    void penClear() override;
    void cleanupPen() override;
    void preparePenColorQuery(float minX, float minY, float maxX, float maxY) override;
    bool samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) override;
    size_t penColorBytes() const override;
    void releasePenColor() override;
};
