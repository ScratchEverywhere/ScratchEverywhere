#pragma once
#include "nonstd/expected.hpp"
#include <renderer.hpp>
#include <se_export.hpp>

namespace NS {
class AutoreleasePool;
}
namespace MTL {
class Device;
class CommandQueue;
class CommandBuffer;
class RenderCommandEncoder;
class RenderPipelineState;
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

class SE_EXPORT Renderer_Metal : public Renderer {
  private:
    MTL::Device *device = nullptr;
    MTL::CommandQueue *queue = nullptr;
    CA::MetalLayer *layer = nullptr;
    MTL::RenderPipelineState *solidPipeline = nullptr;

    NS::AutoreleasePool *framePool = nullptr;
    CA::MetalDrawable *drawable = nullptr;
    MTL::CommandBuffer *commandBuffer = nullptr;
    MTL::RenderCommandEncoder *encoder = nullptr;
    int frameWidth = 0;
    int frameHeight = 0;

    bool clipEnabled = false;
    int clipX = 0, clipY = 0, clipW = 0, clipH = 0;
    bool clipEmpty = false;

    bool edgeSmoothing = false;

    bool createPipelines();
    void applyClip();
    void drawSolidTriangles(const SolidVertex *vertices, size_t count);
    void drawSolidFan(const SolidVertex *vertices, size_t count);

  public:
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
};
