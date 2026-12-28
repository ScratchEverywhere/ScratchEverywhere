#pragma once
#include "nonstd/expected.hpp"
#include "ui_geometry_xbox360.hpp"
#include <platforms/xbox360/frame_times.hpp>
#include <renderer.hpp>
#include <se_export.hpp>

#include <memory>
#include <speech_manager_xbox360.hpp>
#include <vector>
#include <window_xbox360.hpp>
#include <xsdk/gpu.h>
#include <xsdk/shader.h>
#include <xsdk/texture.h>

class SE_EXPORT Renderer_Xbox360 final : public Renderer {
    WindowXbox360 *surface_ = nullptr;
    SpeechManagerXbox360 *speechManager_ = nullptr;
    bool textOpen_ = false;
    uint32_t background_ = 0;
    int targetWidth_ = 0, targetHeight_ = 0;
    XsdkTexture *overrideTarget_ = nullptr;
    bool clipEnabled_ = false;
    int clipX_ = 0, clipY_ = 0, clipWidth_ = 0, clipHeight_ = 0;
    void applyClip();
    bool edgeSmoothing_ = false;
    XsdkShader uiVert_{}, uiFrag_{};
    XsdkBlendState uiBlend_{};
    XsdkDepthStencilState uiDepth_{};
    XsdkRasterState uiRaster_{};
    static constexpr size_t kUiSlots = 8;
    static constexpr size_t kUiMaxVertices = 1024;
    volatile uint32_t *uiVertices_ = nullptr;
    uint32_t uiFences_[kUiSlots]{};
    bool uiUsed_[kUiSlots]{};
    size_t uiSlot_ = 0;
    bool initUi();
    void releaseUi();
    void drawUiMesh(const std::vector<xbox360_ui::Vertex> &vertices);

    struct PenVertex {
        float x, y, z, w;
        float r, g, b, a;
    };
    bool penInitialized_ = false;
    int penW_ = 0, penH_ = 0;
    float penScaleY_ = 1.0f;
    XsdkTexture penTexture_{};
    XsdkShader penVert_{}, penFrag_{};
    XsdkShader penTexVert_{}, penTexFrag_{};
    XsdkSamplerState penSampler_{};
    XsdkSamplerState penPointSampler_{};
    XsdkBlendState penBlend_{}, penBlendOpaque_{}, penBlendComposite_{};
    XsdkDepthStencilState penDepth_{};
    XsdkRasterState penRaster_{};
    static constexpr size_t kPenQuadSlots = 16;
    static constexpr size_t kPenDrawSlots = 4;
    volatile uint32_t *penQuadVerts_ = nullptr;
    volatile uint32_t *penDrawVerts_ = nullptr;
    uint32_t penQuadFences_[kPenQuadSlots]{};
    bool penQuadUsed_[kPenQuadSlots]{};
    size_t penQuadSlot_ = 0;
    uint32_t penDrawFences_[kPenDrawSlots]{};
    bool penDrawUsed_[kPenDrawSlots]{};
    size_t penDrawSlot_ = 0;
    bool penTargetActive_ = false;
    std::vector<PenVertex> penVerts_;
    std::vector<uint8_t> penReadback_;
    bool penReadbackDirty_ = true;
    int penReadbackRowStart_ = 0;
    int penReadbackRowEnd_ = -1;

    static constexpr size_t kGpuClockSlots = 8;
    volatile uint32_t *frameClocks_ = nullptr;
    uint32_t clockSwapFences_[kGpuClockSlots]{};
    bool clockPending_[kGpuClockSlots]{};
    size_t clockSlot_ = 0;
    bool frameClockOpen_ = false;
    uint64_t lastReportedFrames_ = 0;
    uint32_t lastXsdkWaits_ = 0;
    uint64_t lastXsdkWaitedUs_ = 0;
    uint64_t lastXsdkDwords_ = 0;
    uint32_t lastXsdkKicks_ = 0;

    struct FrameMark {
        uint64_t endUs = 0, prepUs = 0, waitUs = 0, uploads = 0;
        Xbox360FrameTimes times;
    } lastFrame_;
    unsigned slowFrameLogs_ = 0;

    void harvestGpuFrameClocks();
    void reportSlowFrame(uint64_t presentUs);
    void logGpuStatsSummary(const char *reason);
    void releasePen();
    void flushPen();
    void drawPenQuad(float x, float y, float w, float h, int sw, int sh, bool opaque);
    void pushPenTri(const PenVertex &a, const PenVertex &b, const PenVertex &c);
    void pushPenQuad(const PenVertex &v0, const PenVertex &v1, const PenVertex &v2, const PenVertex &v3);
    void addPenCircle(float cx, float cy, float radius, float r, float g, float b, float a, unsigned segments);
    void fillRect(int left, int top, int w, int h, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA);

  public:
    Renderer_Xbox360();
    ~Renderer_Xbox360() override;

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
    void setEdgeSmoothing(bool enabled) override;
    void drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;
    void drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;

    bool appShouldRun() override;

    void penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) override;
    void penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) override;
    void penDotFast(Sprite *sprite) override;
    void penDotAccurate(Sprite *sprite) override;
    void penStamp(Sprite *sprite) override;
    void penClear() override;
    void preparePenColorQuery(float minX, float minY, float maxX, float maxY) override;
    bool samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) override;
    size_t penColorBytes() const override { return penReadback_.capacity(); }
};
