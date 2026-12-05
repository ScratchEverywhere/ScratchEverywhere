#!/usr/bin/env python3
"""Host regression tests for Xbox 360 pen target sizing, point filtering, and coordinate mapping."""
from __future__ import annotations

import pathlib
import re
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def extract_pen_methods() -> str:
    src = (ROOT / "source/renderers/xbox360/renderer_xbox360.cpp").read_text(encoding="utf-8")
    src = re.sub(r'__asm__\s+volatile\("sync".*?\);', "", src)
    # Trim up to samplePenColor end and keep initPen, releasePen, drawPenQuad, flushPen, renderPenLayer, penStamp, penClear, preparePenColorQuery, samplePenColor cleanly via compiling the full file with lightweight stubs.
    return src


def main() -> int:
    renderer_src = extract_pen_methods()
    with tempfile.TemporaryDirectory(prefix="xbox360-pen-quality-") as tmp:
        work = pathlib.Path(tmp)
        (work / "xsdk").mkdir()
        (work / "nonstd").mkdir()
        (work / "runtime").mkdir()

        (work / "nonstd/expected.hpp").write_text("#pragma once\nnamespace nonstd { template <class T, class E> struct expected {}; }\n")
        (work / "se_export.hpp").write_text("#pragma once\n#define SE_EXPORT\n")
        (work / "xsdk/kernel.h").write_text("#pragma once\n#include <cstdint>\nusing NTSTATUS = int32_t;\n#define NT_SUCCESS(s) ((s) >= 0)\n")
        (work / "xsdk/shader.h").write_text(
            """#pragma once
#include <cstdint>
#include "kernel.h"
enum { XSDK_SHADER_VERTEX = 0, XSDK_SHADER_PIXEL = 1 };
enum { XSDK_USAGE_POSITION = 0, XSDK_USAGE_COLOR = 1, XSDK_USAGE_TEXCOORD = 2 };
enum { XSDK_VERTEX_FLOAT2 = 0, XSDK_VERTEX_FLOAT4 = 1 };
typedef struct { uint32_t id; } XsdkShader;
typedef struct { uint32_t usage, format, offset_bytes; } XsdkVertexElement;
inline NTSTATUS xsdk_shader_load(XsdkShader *s, const void *, uint32_t bytes) { s->id = bytes ? 1u : 0u; return 0; }
inline void xsdk_shader_free(XsdkShader *s) { s->id = 0; }
inline NTSTATUS xsdk_shader_set_vertex_layout(XsdkShader *, const XsdkVertexElement *, uint32_t, const uint32_t *) { return 0; }
""",
            encoding="utf-8",
        )
        (work / "xsdk/texture.h").write_text(
            """#pragma once
#include <cstdint>
#include <vector>
#include "kernel.h"
enum { XSDK_TEXTURE_MAX_SIZE = 4096 };
enum { XSDK_FORMAT_R8G8B8A8 = 0 };
enum { XSDK_FILTER_POINT = 1, XSDK_FILTER_LINEAR = 2 };
enum { XSDK_ADDRESS_CLAMP = 1 };
typedef struct { int width, height; uint32_t fetch[6]; } XsdkTexture;
typedef struct { uint32_t mag_filter, min_filter, mip_filter, address_u, address_v; } XsdkSampler;
typedef struct { XsdkSampler desc; uint32_t id; uint32_t fetch[6]; } XsdkSamplerState;
struct MockPenState {
    int createdPenW = 0;
    int createdPenH = 0;
    std::vector<XsdkSampler> samplers;
    XsdkSampler boundSampler{};
    bool hasBoundSampler = false;
};
inline MockPenState &mockPenState() { static MockPenState s; return s; }
inline NTSTATUS xsdk_texture_create(XsdkTexture *t, uint32_t, int w, int h, int, bool) {
    t->width = w;
    t->height = h;
    t->fetch[0] = uint32_t(w);
    t->fetch[1] = uint32_t(h);
    mockPenState().createdPenW = w;
    mockPenState().createdPenH = h;
    return 0;
}
inline void xsdk_texture_base_at_corner(XsdkTexture *) {}
inline void xsdk_texture_free(XsdkTexture *) {}
inline void xsdk_texture_download_rows(const XsdkTexture *, uint32_t, uint32_t, uint32_t, void *, uint32_t) {}
inline void xsdk_texture_sampler_state(XsdkSamplerState *out, const XsdkSampler *s) {
    out->desc = *s;
    out->fetch[0] = s->mag_filter;
    out->fetch[1] = s->min_filter;
    out->fetch[2] = s->mip_filter;
    out->fetch[3] = s->address_u;
    out->fetch[4] = s->address_v;
    out->id = static_cast<uint32_t>(mockPenState().samplers.size() + 1);
    mockPenState().samplers.push_back(*s);
}
""",
            encoding="utf-8",
        )
        (work / "xsdk/gpu.h").write_text(
            """#pragma once
#include <cstdint>
#include <vector>
#include "kernel.h"
#include "shader.h"
#include "texture.h"
enum { XSDK_BLEND_ZERO = 0, XSDK_BLEND_ONE = 1, XSDK_BLEND_SRC_ALPHA = 2, XSDK_BLEND_ONE_MINUS_SRC_ALPHA = 3, XSDK_BLEND_OP_ADD = 0 };
enum { XSDK_WRITE_ALL = 0xF, XSDK_CULL_NONE = 0, XSDK_PRIMITIVE_TRIANGLE_LIST = 4 };
enum { XSDK_GPU_CLOCK_WORDS = 3 };
typedef struct { uint32_t color_source, color_dest, alpha_source, alpha_dest, color_op, alpha_op, write_mask; } XsdkBlend;
typedef struct { uint32_t dummy; } XsdkBlendState;
typedef struct { uint32_t dummy; } XsdkDepthStencil;
typedef struct { uint32_t dummy; } XsdkDepthStencilState;
typedef struct { uint32_t cull; } XsdkRaster;
typedef struct { uint32_t dummy; } XsdkRasterState;
typedef struct { uint32_t waits; uint64_t waited_us; uint64_t dwords; uint32_t kicks; uint32_t swap_fence; uint32_t swap_fence_landed; } XsdkGpuStats;
inline volatile uint32_t *xsdk_gpu_alloc(uint32_t bytes) { return new uint32_t[(bytes + 3) / 4](); }
inline void xsdk_gpu_free(volatile uint32_t *p) { delete[] const_cast<uint32_t *>(p); }
inline uint32_t xsdk_gpu_address(volatile const uint32_t *p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }
inline void xsdk_gpu_invalidate(uint32_t, uint32_t) {}
inline uint32_t xsdk_gpu_fence() { return 1; }
inline bool xsdk_gpu_fence_done(uint32_t) { return true; }
inline NTSTATUS xsdk_gpu_wait(uint32_t, uint32_t) { return 0; }
inline void xsdk_gpu_stats(XsdkGpuStats *s) { *s = XsdkGpuStats{}; }
inline void xsdk_gpu_write_clock(uint32_t, bool) {}
inline uint64_t xsdk_gpu_clock_value(volatile const uint32_t *) { return 0; }
inline void xsdk_gpu_set_target(uint32_t, uint32_t) {}
inline void xsdk_gpu_resolve(uint32_t, uint32_t, uint32_t, uint32_t) {}
inline void xsdk_gpu_resolve_texture(const XsdkTexture *, uint32_t) {}
inline void xsdk_gpu_set_scissor(int, int, int, int) {}
inline void xsdk_gpu_set_shaders(const XsdkShader *, const XsdkShader *) {}
inline void xsdk_gpu_set_pixel_constants(uint32_t, const float *, uint32_t) {}
inline void xsdk_gpu_set_vertex_constants(uint32_t, const float *, uint32_t) {}
inline void xsdk_gpu_blend_state(XsdkBlendState *, const XsdkBlend *) {}
inline void xsdk_gpu_set_blend(const XsdkBlendState *) {}
inline void xsdk_gpu_depth_stencil_state(XsdkDepthStencilState *, const XsdkDepthStencil *) {}
inline void xsdk_gpu_set_depth_stencil(const XsdkDepthStencilState *) {}
inline void xsdk_gpu_raster_state(XsdkRasterState *, const XsdkRaster *) {}
inline void xsdk_gpu_set_raster(const XsdkRasterState *) {}
inline void xsdk_gpu_set_texture(uint32_t, const XsdkTexture *, const XsdkSamplerState *samp) {
    if (samp) {
        mockPenState().boundSampler = samp->desc;
        mockPenState().hasBoundSampler = true;
    }
}
inline void xsdk_gpu_set_vertices(uint32_t, uint32_t, uint32_t) {}
inline void xsdk_gpu_draw(uint32_t, uint32_t) {}
""",
            encoding="utf-8",
        )
        (work / "xsdk/text.h").write_text(
            "#pragma once\n#include <cstdint>\n#include \"kernel.h\"\ninline NTSTATUS xsdk_text_open() { return 0; }\ninline void xsdk_text_close() {}\ninline void xsdk_text_draw(int, int, int, uint32_t, const char *) {}\n"
        )
        (work / "costume_shaders_xbox360.hpp").write_text((ROOT / "include/renderers/xbox360/costume_shaders_xbox360.hpp").read_text(encoding="utf-8"), encoding="utf-8")
        (work / "pen_shaders_xbox360.hpp").write_text((ROOT / "include/renderers/xbox360/pen_shaders_xbox360.hpp").read_text(encoding="utf-8"), encoding="utf-8")
        (work / "texture_shaders_xbox360.hpp").write_text((ROOT / "include/renderers/xbox360/texture_shaders_xbox360.hpp").read_text(encoding="utf-8"), encoding="utf-8")
        (work / "log.hpp").write_text("#pragma once\n#include <string>\nnamespace Log { inline void log(const std::string &) {} inline void logWarning(const std::string &) {} inline void logError(const std::string &) {} }\n")
        (work / "os.hpp").write_text("#pragma once\nnamespace OS { inline bool toExit = false; }\n")
        (work / "input.hpp").write_text("#pragma once\n#include <array>\nnamespace Input { struct MP { bool isMoving = false; }; inline MP mousePointer; inline std::array<int,2> getTouchPosition() { return {0,0}; } }\n")
        (work / "speech_manager.hpp").write_text("#pragma once\nclass SpeechManager { public: virtual ~SpeechManager() = default; virtual void render() {} };\n")
        (work / "speech_manager_xbox360.hpp").write_text((ROOT / "include/renderers/xbox360/speech_manager_xbox360.hpp").read_text(encoding="utf-8"), encoding="utf-8")
        (work / "window_xbox360.hpp").write_text(
            """#pragma once
#include <optional>
#include <string>
#include <cstdint>
enum class WindowingBackends { Xbox360 };
class Window {
  public:
    virtual ~Window() = default;
};
class WindowXbox360 : public Window {
  public:
    std::optional<std::string> error;
    int width_ = 1280, height_ = 720;
    uint32_t frameAddr_ = 0;
    int getWidth() const { return width_; }
    int getHeight() const { return height_; }
    bool beginFrame() { return true; }
    void swapBuffers() {}
    void pollEvents() {}
    bool shouldClose() const { return false; }
    uint32_t frameAddress() const { return frameAddr_; }
};
inline WindowXbox360 *createWindow(int w, int h, const std::string &, WindowingBackends) {
    auto *win = new WindowXbox360();
    win->width_ = w;
    win->height_ = h;
    return win;
}
"""
        )
        (work / "image.hpp").write_text(
            """#pragma once
#include <string>
#include <vector>
struct ImageSubrect { int x = 0, y = 0, w = 0, h = 0; };
struct ImageRenderParams {
    float x = 0, y = 0, scale = 1;
    float stretchX = 1, stretchY = 1;
    bool centered = true;
    float opacity = 1;
    int brightness = 0;
    float rotation = 0;
    bool flip = false;
    bool blend = true;
    ImageSubrect *subrect = nullptr;
    float colorEffect = 0, fisheyeEffect = 0, whirlEffect = 0, pixelateEffect = 0, mosaicEffect = 0;
};
struct MockStampRecord {
    ImageRenderParams params;
    int targetW = 0;
    int targetH = 0;
};
class Image {
  public:
    int w = 64, h = 64;
    float ew = 64.0f, eh = 64.0f;
    static inline std::vector<MockStampRecord> stamps;
    virtual ~Image() = default;
    int getWidth() const { return w; }
    int getHeight() const { return h; }
    float getExactWidth() const { return ew; }
    float getExactHeight() const { return eh; }
    void render(ImageRenderParams &p);
};
"""
        )
        (work / "renderer.hpp").write_text(
            """#pragma once
#include <cstdint>
#include <image.hpp>
struct Sprite;
class SpeechManager;
class Window;
class Renderer {
  public:
    bool hasFrameBegan = false;
    std::string error;
    Window *window = nullptr;
    virtual ~Renderer() = default;
    virtual bool initPen() = 0;
    virtual void setRenderTarget(void *, int, int) = 0;
    virtual void clearRenderTarget() = 0;
    virtual bool createSpeechManager() = 0;
    virtual SpeechManager *getSpeechManager() = 0;
    virtual void destroySpeechManager() = 0;
    virtual void beginFrame(int, int, int, int) = 0;
    virtual void endFrame(bool = true) = 0;
    virtual int getWidth() = 0;
    virtual int getHeight() = 0;
    virtual float getPixelDensity() = 0;
    virtual void setClip(int, int, int, int) = 0;
    virtual void clearClip() = 0;
    virtual void renderSprites() = 0;
    virtual void renderPenLayer() = 0;
    virtual void drawBox(int, int, int, int, uint8_t = 0, uint8_t = 0, uint8_t = 0, uint8_t = 255) = 0;
    virtual void drawRoundedBox(int, int, int, int, const CornerRadii &, uint8_t = 0, uint8_t = 0, uint8_t = 0, uint8_t = 255) = 0;
    virtual bool appShouldRun() = 0;
    virtual void penMoveFast(double, double, double, double, Sprite *) = 0;
    virtual void penMoveAccurate(double, double, double, double, Sprite *) = 0;
    virtual void penDotFast(Sprite *) = 0;
    virtual void penDotAccurate(Sprite *) = 0;
    virtual void penStamp(Sprite *) = 0;
    virtual void penClear() = 0;
    virtual void preparePenColorQuery(float, float, float, float) = 0;
    virtual bool samplePenColor(float, float, uint8_t &, uint8_t &, uint8_t &, uint8_t &) = 0;
};
namespace Render {
inline Renderer *globalRenderer = nullptr;
inline Renderer *getGlobalRenderer() { return globalRenderer; }
inline int getWidth() { return globalRenderer->getWidth(); }
inline int getHeight() { return globalRenderer->getHeight(); }
void calculateRenderPosition(Sprite *sprite, const bool isSVG);
inline void renderMonitors() {}
inline void renderTouchControls() {}
}
inline void Image::render(ImageRenderParams &p) {
    stamps.push_back({p, Render::getWidth(), Render::getHeight()});
}
"""
        )
        (work / "runtime/color.hpp").write_text("#pragma once\nstruct PenColor { float transparency = 0; };\nstruct ColorRGBA { float r = 255, g = 0, b = 0; };\ninline ColorRGBA CSBT2RGBA(const PenColor &) { return {}; }\n")
        (work / "runtime/runtime.hpp").write_text(
            """#pragma once
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <image.hpp>
#include <runtime/color.hpp>
struct Costume {
    std::string fullName = "costume1";
    int bitmapResolution = 2;
    double rotationCenterX = 32;
    double rotationCenterY = 32;
    bool isSVG = false;
};
struct Sprite {
    enum { ALL_AROUND, LEFT_RIGHT, NONE } rotationStyle = ALL_AROUND;
    bool visible = true;
    bool isStage = false;
    int currentCostume = 0;
    double xPosition = 0;
    double yPosition = 0;
    double size = 100;
    double stretchX = 100, stretchY = 100;
    double rotation = 90;
    float ghostEffect = 0, brightnessEffect = 0, colorEffect = 0, fisheyeEffect = 0, whirlEffect = 0, pixelateEffect = 0, mosaicEffect = 0;
    int spriteWidth = 64, spriteHeight = 64;
    float spriteWidthExact = 64.0f, spriteHeightExact = 64.0f;
    struct PenData { PenColor color; double size = 4; } penData;
    struct RenderInfo {
        float renderX = 0, renderY = 0, renderScaleY = 1, renderRotation = 0;
        double oldX = -999999.0, oldY = -999999.0, oldSize = -999999.0, oldRotation = -999999.0;
    } renderInfo;
    std::vector<Costume> costumes{Costume{}};
};
namespace Scratch {
inline int projectWidth = 480;
inline int projectHeight = 360;
inline bool hqpen = false;
inline bool bitmapHalfQuality = false;
inline std::vector<Sprite *> sprites;
inline std::unordered_map<std::string, std::shared_ptr<Image>> costumeImages;
std::pair<float, float> screenToScratchCoords(float screenX, float screenY, int windowWidth, int windowHeight);
}
"""
        )
        (work / "runtime/runtime_impl.cpp").write_text(
            """#include <algorithm>
#include <cmath>
#include <renderer.hpp>
#include <runtime/runtime.hpp>
namespace Render {
void calculateRenderPosition(Sprite *sprite, const bool) {
    const int sw = getWidth();
    const int sh = getHeight();
    const auto &c = sprite->costumes[sprite->currentCostume];
    if (sprite->size != sprite->renderInfo.oldSize) {
        sprite->renderInfo.oldSize = sprite->size;
        sprite->renderInfo.oldX = -999999.0;
        sprite->renderInfo.oldY = -999999.0;
        float scale = float((sprite->size * 0.01) / c.bitmapResolution);
        if (sh != Scratch::projectHeight) {
            scale *= std::min(float(sw) / Scratch::projectWidth, float(sh) / Scratch::projectHeight);
        }
        sprite->renderInfo.renderScaleY = scale;
    }
    if (sprite->xPosition != sprite->renderInfo.oldX || sprite->yPosition != sprite->renderInfo.oldY) {
        sprite->renderInfo.oldX = sprite->xPosition;
        sprite->renderInfo.oldY = sprite->yPosition;
        const float rs = std::min(float(sw) / Scratch::projectWidth, float(sh) / Scratch::projectHeight);
        if (sw != Scratch::projectWidth || sh != Scratch::projectHeight) {
            sprite->renderInfo.renderX = float(sprite->xPosition) * rs + sw * 0.5f;
            sprite->renderInfo.renderY = float(-sprite->yPosition) * rs + sh * 0.5f;
        } else {
            sprite->renderInfo.renderX = float(sprite->xPosition) + sw * 0.5f;
            sprite->renderInfo.renderY = float(-sprite->yPosition) + sh * 0.5f;
        }
    }
}
}
namespace Scratch {
std::pair<float, float> screenToScratchCoords(float screenX, float screenY, int windowWidth, int windowHeight) {
    float screenAspect = float(windowWidth) / windowHeight;
    float projectAspect = float(Scratch::projectWidth) / Scratch::projectHeight;
    if (screenAspect > projectAspect) {
        float scale = float(windowHeight) / Scratch::projectHeight;
        float scaledProjectWidth = Scratch::projectWidth * scale;
        float barWidth = (windowWidth - scaledProjectWidth) / 2.0f;
        return {(screenX - barWidth) / scaledProjectWidth * Scratch::projectWidth - (Scratch::projectWidth / 2.0f),
                (Scratch::projectHeight / 2.0f) - (screenY / windowHeight) * Scratch::projectHeight};
    } else if (screenAspect < projectAspect) {
        float scale = float(windowWidth) / Scratch::projectWidth;
        float scaledProjectHeight = Scratch::projectHeight * scale;
        float barHeight = (windowHeight - scaledProjectHeight) / 2.0f;
        return {(screenX / windowWidth) * Scratch::projectWidth - (Scratch::projectWidth / 2.0f),
                (Scratch::projectHeight / 2.0f) - ((screenY - barHeight) / scaledProjectHeight) * Scratch::projectHeight};
    }
    float scale = float(windowWidth) / Scratch::projectWidth;
    return {(screenX / scale) - (Scratch::projectWidth / 2.0f),
            (Scratch::projectHeight / 2.0f) - (screenY / scale)};
}
}
"""
        )
        (work / "renderer_xbox360_stub.cpp").write_text(renderer_src, encoding="utf-8")
        driver = work / "test_driver.cpp"
        driver.write_text(
            """#include <cassert>
#include <cmath>
#include <memory>
#include <runtime/runtime.hpp>
#include "pen_layout_xbox360.hpp"
#include "renderer_xbox360.hpp"

int main() {
    // 1. Target dimensions preserve aspect ratio cleanly
    {
        auto d = xbox360_pen::computePenDimensions(480, 360, 1280, 720, false, 4096);
        assert(d.width == 480 && d.height == 360);
        d = xbox360_pen::computePenDimensions(480, 360, 1280, 720, true, 4096);
        assert(d.width == 960 && d.height == 720);
        d = xbox360_pen::computePenDimensions(640, 360, 1280, 720, true, 4096);
        assert(d.width == 1280 && d.height == 720);
        d = xbox360_pen::computePenDimensions(360, 480, 1280, 720, true, 4096);
        assert(d.width == 540 && d.height == 720);
        d = xbox360_pen::computePenDimensions(0, 0, 1280, 720, true, 4096);
        assert(d.width == 960 && d.height == 720);
    }

    // 2. Stage viewport centering
    {
        auto vp = xbox360_pen::computeStageViewport(480, 360, 1280, 720);
        assert(std::abs(vp.x - 160.0f) < 1e-4f);
        assert(std::abs(vp.y - 0.0f) < 1e-4f);
        assert(std::abs(vp.width - 960.0f) < 1e-4f);
        assert(std::abs(vp.height - 720.0f) < 1e-4f);
    }

    // 3. Pixel mapping at 1x (480x360) and 2x (960x720)
    {
        auto p = xbox360_pen::scratchToPenPixel(0.0, 0.0, 1.0f, 480, 360);
        assert(p.x == 240 && p.y == 180);
        p = xbox360_pen::scratchToPenPixel(-240.0, 180.0, 1.0f, 480, 360);
        assert(p.x == 0 && p.y == 0);
        p = xbox360_pen::scratchToPenPixel(0.0, 0.0, 2.0f, 960, 720);
        assert(p.x == 480 && p.y == 360);
        p = xbox360_pen::scratchToPenPixel(50.0, -25.0, 2.0f, 960, 720);
        assert(p.x == 580 && p.y == 410);
    }

    // 4. Production Renderer_Xbox360::initPen / renderPenLayer / penStamp with hqpen=false
    {
        mockPenState() = MockPenState{};
        Image::stamps.clear();
        Scratch::projectWidth = 480;
        Scratch::projectHeight = 360;
        Scratch::hqpen = false;
        Renderer_Xbox360 renderer;
        Render::globalRenderer = &renderer;
        assert(renderer.initPen());
        assert(mockPenState().createdPenW == 480);
        assert(mockPenState().createdPenH == 360);
        assert(mockPenState().samplers.size() == 2);
        for (const auto &s : mockPenState().samplers) {
            assert(s.mag_filter == XSDK_FILTER_POINT);
            assert(s.min_filter == XSDK_FILTER_POINT);
            assert(s.mip_filter == XSDK_FILTER_POINT);
            assert(s.address_u == XSDK_ADDRESS_CLAMP);
            assert(s.address_v == XSDK_ADDRESS_CLAMP);
        }

        renderer.hasFrameBegan = true;
        renderer.renderPenLayer();
        assert(mockPenState().hasBoundSampler);
        assert(mockPenState().boundSampler.mag_filter == XSDK_FILTER_POINT);

        Sprite sprite;
        sprite.xPosition = 50.0;
        sprite.yPosition = 25.0;
        sprite.size = 100.0;
        sprite.stretchX = 200.0;
        sprite.stretchY = 50.0;
        sprite.costumes[0].bitmapResolution = 2;
        auto img = std::make_shared<Image>();
        Scratch::costumeImages[sprite.costumes[0].fullName] = img;

        // Pre-populate cached 1280x720 renderInfo (as renderSprites does) before stamping.
        Render::calculateRenderPosition(&sprite, false);
        assert(std::abs(sprite.renderInfo.renderX - (160.0f + 580.0f)) < 1e-3f);
        renderer.penStamp(&sprite);
        assert(Image::stamps.size() == 1);
        assert(Image::stamps[0].targetW == 480 && Image::stamps[0].targetH == 360);
        assert(std::abs(Image::stamps[0].params.x - 290.0f) < 1e-3f);
        assert(std::abs(Image::stamps[0].params.y - 155.0f) < 1e-3f);
        assert(std::abs(Image::stamps[0].params.scale - 0.5f) < 1e-4f);
        assert(Image::stamps[0].params.stretchX == 2.0f);
        assert(Image::stamps[0].params.stretchY == 0.5f);
        // Window resolution & cached renderInfo remain consistent after penStamp
        assert(renderer.getWidth() == 1280 && renderer.getHeight() == 720);
        assert(std::abs(sprite.renderInfo.renderScaleY - 1.0f) < 1e-4f);
    }

    // 5. Production Renderer_Xbox360::initPen / renderPenLayer / penStamp with hqpen=true
    {
        mockPenState() = MockPenState{};
        Image::stamps.clear();
        Scratch::projectWidth = 480;
        Scratch::projectHeight = 360;
        Scratch::hqpen = true;
        Renderer_Xbox360 renderer;
        Render::globalRenderer = &renderer;
        assert(renderer.initPen());
        assert(mockPenState().createdPenW == 960);
        assert(mockPenState().createdPenH == 720);

        Sprite sprite;
        sprite.xPosition = 50.0;
        sprite.yPosition = 25.0;
        sprite.size = 100.0;
        sprite.costumes[0].bitmapResolution = 2;
        auto img = std::make_shared<Image>();
        Scratch::costumeImages[sprite.costumes[0].fullName] = img;

        Render::calculateRenderPosition(&sprite, false);
        renderer.penStamp(&sprite);
        assert(Image::stamps.size() == 1);
        assert(Image::stamps[0].targetW == 960 && Image::stamps[0].targetH == 720);
        assert(std::abs(Image::stamps[0].params.x - 580.0f) < 1e-3f);
        assert(std::abs(Image::stamps[0].params.y - 310.0f) < 1e-3f);
        assert(std::abs(Image::stamps[0].params.scale - 1.0f) < 1e-4f);
        assert(renderer.getWidth() == 1280 && renderer.getHeight() == 720);
    }

    return 0;
}
""",
            encoding="utf-8",
        )
        exe = work / "test_pen_quality"
        # Use the actual upstream corner structure in the lightweight renderer fixture.
        real_header = (ROOT / "include/renderer.hpp").read_text()
        corners = real_header[real_header.index("struct SE_EXPORT CornerRadii"):real_header.index("class SE_EXPORT Renderer {")].replace("SE_EXPORT ", "")
        fixture = work / "renderer.hpp"
        fixture.write_text(fixture.read_text().replace("class Renderer {", corners + "\nclass Renderer {"))
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-I",
                str(work),
                "-I",
                str(ROOT / "include/renderers/xbox360"),
                str(work / "runtime/runtime_impl.cpp"),
                str(work / "renderer_xbox360_stub.cpp"),
                str(driver),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
        print("PASS: Xbox 360 pen dimensions (480x360 normal / 960x720 HQ), XSDK_FILTER_POINT sampler, and stage-to-pen stamp mapping verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
