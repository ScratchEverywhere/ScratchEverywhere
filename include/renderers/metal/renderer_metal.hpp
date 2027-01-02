#pragma once
#include "nonstd/expected.hpp"
#include <chrono>
#include <cstdint>
#include <penColorCache.hpp>
#include <penLine.hpp>
#include <renderer.hpp>
#include <se_export.hpp>
#include <vector>

namespace NS {
class AutoreleasePool;
}
namespace MTL {
class Device;
class CommandQueue;
class CommandBuffer;
class RenderCommandEncoder;
class RenderPipelineState;
class SamplerState;
class Texture;
class Buffer;
} // namespace MTL
namespace CA {
class MetalLayer;
class MetalDrawable;
} // namespace CA

struct SolidVertex {
    float x, y;
    float r, g, b, a;
};
static_assert(sizeof(SolidVertex) == 24, "SolidVertex has to match the packed layout in the Metal shader");

enum class SpriteBlend : uint8_t {
    Opaque,
    Alpha,
    Premultiplied,
};

struct TexturedVertex {
    float x, y;
    float u, v;
};
static_assert(sizeof(TexturedVertex) == 16, "TexturedVertex has to match SpriteVertex in the Metal shader");

struct SpriteParams {
    float opacity = 1.0f;
    float brightness = 0.0f;
    float color = 0.0f;
    float fisheye = 0.0f;
    float whirl = 0.0f;
    float pixelate = 0.0f;
    float mosaic = 0.0f;
    float premult = 0.0f;
    float texWidth = 0.0f;
    float texHeight = 0.0f;
    float cropLeft = 0.0f;
    float cropTop = 0.0f;
    float cropRight = 1.0f;
    float cropBottom = 1.0f;
};
static_assert(sizeof(SpriteParams) == 56, "SpriteParams has to match the Metal shader's layout");

class SE_EXPORT Renderer_Metal : public Renderer {
  private:
    MTL::Device *device = nullptr;
    MTL::CommandQueue *queue = nullptr;
    CA::MetalLayer *layer = nullptr;
    MTL::RenderPipelineState *solidPipeline = nullptr;
    MTL::RenderPipelineState *spriteBlendPipeline = nullptr;
    MTL::RenderPipelineState *spriteOpaquePipeline = nullptr;
    MTL::RenderPipelineState *textPipeline = nullptr;
    MTL::RenderPipelineState *spritePremultipliedPipeline = nullptr;
    MTL::RenderPipelineState *penLinePipeline = nullptr;
    MTL::RenderPipelineState *penSpritePipeline = nullptr;
    MTL::SamplerState *nearestSampler = nullptr;
    MTL::SamplerState *linearSampler = nullptr;

    NS::AutoreleasePool *framePool = nullptr;
    CA::MetalDrawable *drawable = nullptr;
    MTL::CommandBuffer *commandBuffer = nullptr;
    MTL::RenderCommandEncoder *encoder = nullptr;
    int frameWidth = 0;
    int frameHeight = 0;

    bool clipEnabled = false;
    int clipX = 0, clipY = 0, clipW = 0, clipH = 0;
    bool clipEmpty = false;

    std::chrono::steady_clock::time_point lastPresentTime{};
    bool edgeSmoothing = false;

    MTL::Texture *frameMSTexture = nullptr;
    int frameSamples = 1;
    void ensureFrameMSTexture(int width, int height);

    MTL::Texture *penTexture = nullptr;
    MTL::Texture *penMSTexture = nullptr;
    int penWidth = 0;
    int penHeight = 0;
    MTL::CommandBuffer *penCommandBuffer = nullptr;
    MTL::RenderCommandEncoder *penEncoder = nullptr;
    std::vector<PenLine> penBatch;
    bool penTargetActive = false;
    bool penClearPending = false;

    PenColorCache penColorCache;

    bool createPenCanvas();
    void destroyPenCanvas();
    void openPenPass();
    void closePenPass();
    void flushPenBatch();
    void penBegin(float minX, float minY, float maxX, float maxY);
    void appendPenLine(Sprite *sprite, double x0, double y0, double x1, double y1, float radius);

    bool createPipelines();
    void applyClip();
    void redrawForLiveResize();
    void drawSolidTriangles(const SolidVertex *vertices, size_t count);
    void drawSolidFan(const SolidVertex *vertices, size_t count);

  public:
    MTL::Device *getDevice() const { return device; }

    void drawTexturedQuad(MTL::Texture *texture, bool smooth, SpriteBlend blend, const TexturedVertex (&quad)[4], const SpriteParams &params);

    void drawGlyphs(MTL::Texture *atlas, const TexturedVertex *triangles, size_t count, const float (&color)[4]);

    Renderer_Metal();
    ~Renderer_Metal() override;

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

    void setClip(int x, int y, int w, int h) override;
    void clearClip() override;

    void renderSprites() override;
    void renderPenLayer() override;

    void drawBox(int w, int h, int x, int y, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;
    void drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;
    void setEdgeSmoothing(bool enabled) override;
    void drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;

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
