#pragma once
#if defined(__EMSCRIPTEN__) || defined(__PS4__) || defined(__ANDROID__)
#include <GLES3/gl3.h>
#elif __has_include(<glad/gl.h>)
#include <glad/gl.h>
#else
#include <glad/glad.h>
#endif

#include "nonstd/expected.hpp"
#include <renderer.hpp>
#include <se_export.hpp>

#if defined(__EMSCRIPTEN__) || defined(__PS4__) || defined(__ANDROID__)
#define SE_GL_SHADER_VERSION "#version 300 es\n"
#define SE_GL_FRAG_PRECISION "precision highp float;\n"
#else
#define SE_GL_SHADER_VERSION "#version 410 core\n"
#define SE_GL_FRAG_PRECISION ""
#endif

struct SpriteUniforms {
    GLint projection = -1, model = -1, tex = -1, opacity = -1, brightness = -1;
    GLint color = -1, fisheye = -1, whirl = -1, pixelate = -1, mosaic = -1, texSize = -1, premult = -1, crop = -1;
};

const SpriteUniforms &getSpriteUniforms();

class SE_EXPORT Renderer_GLCore : public Renderer {
  public:
    Renderer_GLCore();
    ~Renderer_GLCore() override;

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
    void setEdgeSmoothing(bool enabled) override;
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
