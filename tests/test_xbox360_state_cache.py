#!/usr/bin/env python3
"""Host regression tests for Stage 3 Xbox 360 Xenos GPU state cache and telemetry."""
from __future__ import annotations

import pathlib
import re
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def load_source(rel: str) -> str:
    text = (ROOT / rel).read_text(encoding="utf-8")
    return re.sub(r'__asm__\s+volatile\("sync".*?\);', "", text)


def main() -> int:
    renderer_src = load_source("source/renderers/xbox360/renderer_xbox360.cpp")
    quad_src = load_source("source/renderers/xbox360/textured_quad_xbox360.cpp")

    with tempfile.TemporaryDirectory(prefix="xbox360-state-cache-") as tmp:
        work = pathlib.Path(tmp)
        (work / "xsdk").mkdir()
        (work / "nonstd").mkdir()
        (work / "runtime").mkdir()

        (work / "nonstd/expected.hpp").write_text(
            "#pragma once\nnamespace nonstd { template <class T, class E> struct expected {}; }\n",
            encoding="utf-8",
        )
        (work / "se_export.hpp").write_text("#pragma once\n#define SE_EXPORT\n", encoding="utf-8")
        (work / "xsdk/kernel.h").write_text(
            "#pragma once\n#include <cstdint>\nusing NTSTATUS = int32_t;\n#define NT_SUCCESS(s) ((s) >= 0)\n",
            encoding="utf-8",
        )
        (work / "xsdk/shader.h").write_text(
            """#pragma once
#include <cstdint>
#include "kernel.h"
enum { XSDK_SHADER_VERTEX = 0, XSDK_SHADER_PIXEL = 1 };
enum {
    XSDK_USAGE_POSITION = 0,
    XSDK_USAGE_COLOR = 10,
    XSDK_USAGE_TEXCOORD = 5
};
enum { XSDK_VERTEX_FLOAT2 = 0, XSDK_VERTEX_FLOAT4 = 1 };
typedef struct { uint32_t id; const void *ptr; uint32_t bytes; } XsdkShader;
typedef struct { uint32_t usage, format, offset_bytes; } XsdkVertexElement;
inline uint32_t &mockNextShaderId() { static uint32_t id = 10; return id; }
inline NTSTATUS xsdk_shader_load(XsdkShader *s, const void *ptr, uint32_t bytes) {
    s->id = mockNextShaderId()++;
    s->ptr = ptr;
    s->bytes = bytes;
    return 0;
}
inline void xsdk_shader_free(XsdkShader *s) { s->id = 0; s->ptr = nullptr; s->bytes = 0; }
inline NTSTATUS xsdk_shader_set_vertex_layout(XsdkShader *, const XsdkVertexElement *, uint32_t, const uint32_t *) { return 0; }
""",
            encoding="utf-8",
        )
        (work / "xsdk/texture.h").write_text(
            """#pragma once
#include <cstdint>
#include "kernel.h"
enum { XSDK_TEXTURE_MAX_SIZE = 8192 };
enum { XSDK_FORMAT_R8G8B8A8 = 0 };
enum { XSDK_FILTER_POINT = 0, XSDK_FILTER_LINEAR = 1 };
enum { XSDK_ADDRESS_CLAMP = 2 };
typedef struct {
    uint32_t address;
    int width;
    int height;
    uint32_t generation;
    bool tiled; // Deliberate padding before the emitted descriptor words.
    uint32_t fetch[6];
} XsdkTexture;
typedef struct {
    uint32_t mag_filter, min_filter, mip_filter, address_u, address_v;
} XsdkSampler;
typedef struct {
    uint32_t fetch[6];
} XsdkSamplerState;
""",
            encoding="utf-8",
        )
        (work / "xsdk/gpu.h").write_text(
            """#pragma once
#include <cassert>
#include <cstddef>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include "kernel.h"
#include "shader.h"
#include "texture.h"
enum {
    XSDK_BLEND_ZERO = 0,
    XSDK_BLEND_ONE = 1,
    XSDK_BLEND_SRC_ALPHA = 6,
    XSDK_BLEND_ONE_MINUS_SRC_ALPHA = 7,
    XSDK_BLEND_OP_ADD = 0,
};
enum { XSDK_WRITE_ALL = 0xF, XSDK_CULL_NONE = 0, XSDK_PRIMITIVE_TRIANGLE_LIST = 4 };
enum { XSDK_GPU_CLOCK_WORDS = 3 };
typedef struct {
    uint32_t color_source, color_dest, alpha_source, alpha_dest, color_op, alpha_op, write_mask;
} XsdkBlend;
typedef struct {
    uint32_t blend_control;
    uint32_t color_mask;
    uint32_t color_control;
} XsdkBlendState;
typedef struct { uint32_t dummy; } XsdkDepthStencil;
typedef struct {
    uint32_t depth_control;
    uint32_t stencil_ref_mask;
    uint32_t stencil_ref_mask_back;
} XsdkDepthStencilState;
typedef struct { uint32_t cull; } XsdkRaster;
typedef struct {
    uint32_t mode_control;
    uint32_t polygon_offset[4];
    uint32_t clip_control;
} XsdkRasterState;
typedef struct {
    uint32_t waits;
    uint64_t waited_us;
    uint64_t dwords;
    uint32_t kicks;
    uint32_t swap_fence;
    uint32_t swap_fence_landed;
} XsdkGpuStats;

struct MockGpuHardwareState {
    uint32_t targetW = 1280, targetH = 720;
    const XsdkShader *loadedVs = nullptr;
    const XsdkShader *loadedPs = nullptr;
    bool fixedValid = false;
    XsdkBlendState blend{};
    XsdkDepthStencilState depth{};
    XsdkRasterState raster{};
    int scissor[4]{0, 0, 1280, 720};
    bool texValid = false;
    XsdkTexture tex{};
    XsdkSamplerState sampler{};
    bool psConstValid[256]{};
    float psConsts[256][4]{};

    uint64_t xsdkDwords = 0;
    uint64_t shaderCalls = 0;
    uint64_t literalCalls = 0;
    uint64_t pushCalls = 0;
    uint64_t blendCalls = 0;
    uint64_t depthCalls = 0;
    uint64_t rasterCalls = 0;
    uint64_t scissorCalls = 0;
    uint64_t textureCalls = 0;
    uint64_t draws = 0;

    void wipeHardwareOnSwap() {
        loadedVs = nullptr;
        loadedPs = nullptr;
        fixedValid = false;
        blend = XsdkBlendState{};
        depth = XsdkDepthStencilState{};
        raster = XsdkRasterState{};
        scissor[0] = scissor[1] = scissor[2] = scissor[3] = 0;
        texValid = false;
        tex = XsdkTexture{};
        sampler = XsdkSamplerState{};
        for (int i = 0; i < 256; ++i) {
            psConstValid[i] = false;
            for (int c = 0; c < 4; ++c) psConsts[i][c] = 0.0f;
        }
    }

    void resetCounters() {
        xsdkDwords = 0;
        shaderCalls = 0;
        literalCalls = 0;
        pushCalls = 0;
        blendCalls = 0;
        depthCalls = 0;
        rasterCalls = 0;
        scissorCalls = 0;
        textureCalls = 0;
        draws = 0;
    }
};

inline MockGpuHardwareState &mockGpu() {
    static MockGpuHardwareState s;
    return s;
}

inline uint32_t &mockNextTexAddr() { static uint32_t a = 0x10000000u; return a; }

inline NTSTATUS xsdk_texture_create(XsdkTexture *t, uint32_t, int w, int h, int, bool) {
    t->address = mockNextTexAddr();
    mockNextTexAddr() += 0x10000u;
    t->width = w;
    t->height = h;
    t->generation = 1;
    t->fetch[0] = t->address;
    t->fetch[1] = uint32_t(t->width);
    t->fetch[2] = uint32_t(t->height);
    return 0;
}
inline void xsdk_texture_upload(XsdkTexture *t, uint32_t, const void *, uint32_t) {
    if (t) { ++t->generation; t->fetch[3] = t->generation; }
}
inline void xsdk_texture_base_at_corner(XsdkTexture *) {}
inline void xsdk_texture_free(XsdkTexture *t) {
    if (t) *t = XsdkTexture{};
}
inline void xsdk_texture_download_rows(const XsdkTexture *, uint32_t, uint32_t, uint32_t, void *, uint32_t) {}
inline void xsdk_texture_sampler_state(XsdkSamplerState *out, const XsdkSampler *s) {
    std::memset(out, 0, sizeof(*out));
    out->fetch[0] = s->mag_filter;
    out->fetch[1] = s->min_filter;
    out->fetch[2] = s->mip_filter;
    out->fetch[3] = s->address_u;
    out->fetch[4] = s->address_v;
    out->fetch[5] = 1;
}

inline volatile uint32_t *xsdk_gpu_alloc(uint32_t bytes) { return new uint32_t[(bytes + 3) / 4](); }
inline void xsdk_gpu_free(volatile uint32_t *p) { delete[] const_cast<uint32_t *>(p); }
inline uint32_t xsdk_gpu_address(volatile const uint32_t *p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }
inline void xsdk_gpu_invalidate(uint32_t, uint32_t) {}
inline uint32_t xsdk_gpu_fence() { return 1; }
inline bool xsdk_gpu_fence_done(uint32_t) { return true; }
inline NTSTATUS xsdk_gpu_wait(uint32_t, uint32_t) { return 0; }
inline void xsdk_gpu_stats(XsdkGpuStats *s) {
    *s = XsdkGpuStats{};
    s->dwords = mockGpu().xsdkDwords;
}
inline void xsdk_gpu_write_clock(uint32_t, bool) { mockGpu().xsdkDwords += 5; }
inline uint64_t xsdk_gpu_clock_value(volatile const uint32_t *) { return 0; }
inline void xsdk_gpu_set_target(uint32_t w, uint32_t h) {
    auto &g = mockGpu();
    g.targetW = w;
    g.targetH = h;
    g.fixedValid = false;
    g.blend = XsdkBlendState{};
    g.depth = XsdkDepthStencilState{};
    g.raster = XsdkRasterState{};
    g.scissor[0] = 0; g.scissor[1] = 0; g.scissor[2] = int(w); g.scissor[3] = int(h);
    g.xsdkDwords += 20;
}
inline void xsdk_gpu_resolve(uint32_t, uint32_t, uint32_t, uint32_t) {
    auto &g = mockGpu();
    g.fixedValid = false;
    g.xsdkDwords += 18;
}
inline void xsdk_gpu_resolve_texture(const XsdkTexture *, uint32_t) {
    auto &g = mockGpu();
    g.fixedValid = false;
    g.xsdkDwords += 18;
}
inline void xsdk_gpu_set_scissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    auto &g = mockGpu();
    ++g.scissorCalls;
    g.scissor[0] = int(x); g.scissor[1] = int(y); g.scissor[2] = int(w); g.scissor[3] = int(h);
    g.xsdkDwords += 3;
}
inline void xsdk_gpu_set_shaders(const XsdkShader *vs, const XsdkShader *ps) {
    auto &g = mockGpu();
    ++g.shaderCalls;
    // Mirror XSDK loaded_vertex/loaded_pixel deduplication
    if (g.loadedVs != vs || g.loadedPs != ps) {
        g.loadedVs = vs;
        g.loadedPs = ps;
        g.xsdkDwords += 8;
    }
}
inline void xsdk_gpu_set_pixel_constants(uint32_t first, const float *values, uint32_t count) {
    auto &g = mockGpu();
    if (first == 0) ++g.pushCalls;
    else ++g.literalCalls;
    for (uint32_t i = 0; i < count; ++i) {
        std::memcpy(g.psConsts[first + i], values + i * 4, 16);
        g.psConstValid[first + i] = true;
    }
    const uint32_t firstBlock = first / 4;
    const uint32_t lastBlock = (first + count - 1) / 4;
    const uint32_t blocks = lastBlock - firstBlock + 1;
    g.xsdkDwords += 2 + blocks * 16;
}
inline void xsdk_gpu_set_vertex_constants(uint32_t, const float *, uint32_t count) {
    mockGpu().xsdkDwords += 2 + ((count + 3) / 4) * 16;
}
inline void xsdk_gpu_blend_state(XsdkBlendState *out, const XsdkBlend *b) {
    std::memset(out, 0, sizeof(*out));
    out->blend_control = (b->color_source << 0) | (b->color_dest << 8);
    out->color_mask = b->write_mask;
    out->color_control = (b->alpha_source << 0) | (b->alpha_dest << 8);
}
inline void xsdk_gpu_set_blend(const XsdkBlendState *b) {
    auto &g = mockGpu();
    ++g.blendCalls;
    if (b) g.blend = *b;
    g.fixedValid = true;
    g.xsdkDwords += 7;
}
inline void xsdk_gpu_depth_stencil_state(XsdkDepthStencilState *out, const XsdkDepthStencil *) {
    std::memset(out, 0, sizeof(*out));
    out->depth_control = 0x1111u;
}
inline void xsdk_gpu_set_depth_stencil(const XsdkDepthStencilState *d) {
    auto &g = mockGpu();
    ++g.depthCalls;
    if (d) g.depth = *d;
    g.xsdkDwords += 5;
}
inline void xsdk_gpu_raster_state(XsdkRasterState *out, const XsdkRaster *r) {
    std::memset(out, 0, sizeof(*out));
    out->mode_control = r->cull;
}
inline void xsdk_gpu_set_raster(const XsdkRasterState *r) {
    auto &g = mockGpu();
    ++g.rasterCalls;
    if (r) g.raster = *r;
    g.xsdkDwords += 7;
}
inline void xsdk_gpu_set_texture(uint32_t, const XsdkTexture *t, const XsdkSamplerState *s) {
    auto &g = mockGpu();
    ++g.textureCalls;
    if (t && s) {
        g.tex = *t;
        g.sampler = *s;
        g.texValid = true;
    } else {
        g.texValid = false;
    }
    g.xsdkDwords += 8;
}
inline void xsdk_gpu_set_vertices(uint32_t, uint32_t, uint32_t) { mockGpu().xsdkDwords += 3; }
inline void xsdk_gpu_draw(uint32_t, uint32_t) {
    auto &g = mockGpu();
    assert(g.loadedVs != nullptr && g.loadedPs != nullptr);
    assert(g.fixedValid);
    assert(g.psConstValid[0]);
    ++g.draws;
    g.xsdkDwords += 6;
}
""",
            encoding="utf-8",
        )
        (work / "xsdk/text.h").write_text(
            """#pragma once
#include <cstdint>
#include "gpu.h"
inline NTSTATUS xsdk_text_open() { return 0; }
inline void xsdk_text_close() {}
inline void xsdk_text_draw(int, int, int, uint32_t, const char *) {
    auto &g = mockGpu();
    // Simulate xsdk_text_draw clobbering shaders, fixed state, tex0, and c0 (leaving c3..c27 intact)
    static const XsdkShader textVs{9001, nullptr, 16};
    static const XsdkShader textPs{9002, nullptr, 16};
    g.loadedVs = &textVs;
    g.loadedPs = &textPs;
    g.blend.blend_control = 0xDEAD0001u;
    g.depth.depth_control = 0xDEAD0002u;
    g.raster.mode_control = 0xDEAD0003u;
    g.texValid = false;
    g.psConsts[0][0] = -999.0f;
    g.psConstValid[0] = true;
    g.xsdkDwords += 40;
}
""",
            encoding="utf-8",
        )
        for hdr in (
            "costume_shaders_xbox360.hpp",
            "costume_shader_select_xbox360.hpp",
            "pen_layout_xbox360.hpp",
            "pen_shaders_xbox360.hpp",
            "texture_shaders_xbox360.hpp",
            "speech_manager_xbox360.hpp",
        ):
            (work / hdr).write_text(
                (ROOT / f"include/renderers/xbox360/{hdr}").read_text(encoding="utf-8"),
                encoding="utf-8",
            )
        (work / "log.hpp").write_text(
            """#pragma once
#include <string>
#include <vector>
namespace Log {
inline std::vector<std::string> &logs() { static std::vector<std::string> v; return v; }
inline void log(const std::string &s) { logs().push_back(s); }
inline void logWarning(const std::string &) {}
inline void logError(const std::string &) {}
}
""",
            encoding="utf-8",
        )
        (work / "os.hpp").write_text("#pragma once\nnamespace OS { inline bool toExit = false; }\n", encoding="utf-8")
        (work / "input.hpp").write_text(
            "#pragma once\n#include <array>\nnamespace Input { struct MP { bool isMoving = false; }; inline MP mousePointer; inline std::array<int,2> getTouchPosition() { return {0,0}; } }\n",
            encoding="utf-8",
        )
        (work / "speech_manager.hpp").write_text(
            "#pragma once\nclass SpeechManager { public: virtual ~SpeechManager() = default; virtual void render() {} };\n",
            encoding="utf-8",
        )
        (work / "window_xbox360.hpp").write_text(
            """#pragma once
#include <optional>
#include <string>
#include <cstdint>
#include <xsdk/gpu.h>
enum class WindowingBackends { Xbox360 };
class Window { public: virtual ~Window() = default; };
class WindowXbox360 : public Window {
  public:
    std::optional<std::string> error;
    int width_ = 1280, height_ = 720;
    uint32_t frameAddr_ = 0;
    int getWidth() const { return width_; }
    int getHeight() const { return height_; }
    bool beginFrame() { return true; }
    void swapBuffers() { mockGpu().wipeHardwareOnSwap(); }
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
""",
            encoding="utf-8",
        )
        (work / "image.hpp").write_text(
            """#pragma once
#include <cstdint>
enum ImageFormat { IMAGE_FORMAT_NONE, IMAGE_FORMAT_RGBA32 };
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
struct ImageData {
    int width = 0, height = 0;
    ImageFormat format = IMAGE_FORMAT_NONE;
    int pitch = 0;
    void *pixels = nullptr;
    float scale = 1.0f;
};
class Image {
  public:
    virtual ~Image() = default;
    virtual int getWidth() = 0;
    virtual int getHeight() = 0;
    virtual float getExactWidth() = 0;
    virtual float getExactHeight() = 0;
    virtual void render(ImageRenderParams &params) = 0;
};
""",
            encoding="utf-8",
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
""",
            encoding="utf-8",
        )
        (work / "runtime/color.hpp").write_text(
            """#pragma once
struct ColorRGBA { float r = 255, g = 0, b = 0, a = 255; };
struct PenColor { float hue = 0, saturation = 100, brightness = 100, transparency = 0; };
inline ColorRGBA CSBT2RGBA(const PenColor &) { return ColorRGBA{}; }
""",
            encoding="utf-8",
        )
        (work / "runtime/runtime.hpp").write_text(
            """#pragma once
#include <string>
#include <unordered_map>
#include <vector>
#include <image.hpp>
#include "color.hpp"
struct Costume { std::string fullName; bool isSVG = false; float bitmapResolution = 1.0f; };
struct PenData { bool down = false; float size = 2.0f; PenColor color{}; };
struct RenderInfo { float renderX = 0, renderY = 0, renderScaleY = 1, renderRotation = 0; };
struct Sprite {
    enum RotationStyle { ALL_AROUND, LEFT_RIGHT, NONE };
    bool isStage = false;
    bool visible = true;
    int currentCostume = 0;
    float xPosition = 0, yPosition = 0, size = 100, rotation = 90;
    float stretchX = 100, stretchY = 100;
    RotationStyle rotationStyle = ALL_AROUND;
    float ghostEffect = 0, brightnessEffect = 0, colorEffect = 0, fisheyeEffect = 0, whirlEffect = 0, pixelateEffect = 0, mosaicEffect = 0;
    int spriteWidth = 0, spriteHeight = 0;
    float spriteWidthExact = 0, spriteHeightExact = 0;
    RenderInfo renderInfo{};
    std::vector<Costume> costumes;
    PenData penData{};
};
namespace Scratch {
inline int projectWidth = 480, projectHeight = 360;
inline bool hqpen = false;
inline bool bitmapHalfQuality = false;
inline std::vector<Sprite *> sprites;
inline std::unordered_map<std::string, Image *> costumeImages;
inline std::pair<float, float> screenToScratchCoords(float, float, int, int) { return {0.0f, 0.0f}; }
}
namespace Render {
inline void calculateRenderPosition(Sprite *s, const bool) {
    s->renderInfo.renderX = 640.0f;
    s->renderInfo.renderY = 360.0f;
    s->renderInfo.renderScaleY = 1.0f;
    s->renderInfo.renderRotation = 0.0f;
}
}
""",
            encoding="utf-8",
        )

        # Compatibility wrapper matching renderer_xbox360/textured_quad headers
        (work / "textured_quad_stub.cpp").write_text(
            quad_src.replace(
                "void TexturedQuadXbox360::render(const ImageRenderParams &p, int iw, int ih, int sw, int sh) {",
                "void TexturedQuadXbox360::render(const ImageRenderParams &p, int iw, int ih, int sw, int sh) {",
            ),
            encoding="utf-8",
        )
        (work / "renderer_stub.cpp").write_text(renderer_src, encoding="utf-8")

        driver = work / "test_driver.cpp"
        driver.write_text(
            """#include <cassert>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <xsdk/gpu.h>
#include "costume_shaders_xbox360.hpp"
#include "gpu_state_cache_xbox360.hpp"
#include "gpu_stats_xbox360.hpp"
#include <log.hpp>
#include "renderer_xbox360.hpp"
#include "textured_quad_xbox360.hpp"

namespace {
void assertStatsInvariants() {
    const auto &s = xbox360GpuStats();
    assert(s.shaderRequests == s.shaderSwitches + s.shaderSkipped);
    assert(s.constantRequests == s.constantUploads + s.constantSkipped);
    assert(s.constantRegistersRequested == s.constantRegisters + s.constantRegistersSkipped);
    assert(s.literalRequests == s.literalUploads + s.literalSkipped);
    assert(s.literalRegistersRequested == s.literalRegisters + s.literalRegistersSkipped);
    assert(s.stateRequests == s.stateChanges + s.stateSkipped);
    assert(s.textureRequests == s.textureBindings + s.textureSkipped);
}
}

int main() {
    Renderer_Xbox360 renderer;
    Render::globalRenderer = &renderer;
    assert(renderer.error.empty());

    std::vector<uint8_t> pixels(32 * 32 * 4, 255);
    ImageData img{};
    img.width = 32;
    img.height = 32;
    img.pitch = 32 * 4;
    img.format = IMAGE_FORMAT_RGBA32;
    img.pixels = pixels.data();

    TexturedQuadXbox360 quadA(img, 1280, 720, false);
    TexturedQuadXbox360 quadB(img, 1280, 720, false);
    assert(xbox360GpuStats().textureUploads == 2);

    // -------------------------------------------------------------------------
    // Test 1: Same-frame fast quad deduplication across DIFFERENT quad instances
    // -------------------------------------------------------------------------
    renderer.beginFrame(0, 0, 0, 0);
    xbox360GpuStats().reset();
    mockGpu().resetCounters();

    ImageRenderParams fastParams{};
    quadA.render(fastParams, 32, 32, 1280, 720);
    quadA.render(fastParams, 32, 32, 1280, 720); // Identical quad & params -> skip EVERYTHING except vertices+draw
    quadB.render(fastParams, 32, 32, 1280, 720); // Different quad, identical shader/push/blend/depth/raster -> only tex0 binds!
    assertStatsInvariants();

    assert(mockGpu().draws == 3);
    assert(mockGpu().shaderCalls == 1);
    assert(mockGpu().pushCalls == 1);
    assert(mockGpu().literalCalls == 0);
    assert(mockGpu().blendCalls == 1);
    assert(mockGpu().depthCalls == 1);
    assert(mockGpu().rasterCalls == 1);
    assert(mockGpu().textureCalls == 2);

    // -------------------------------------------------------------------------
    // Test 2: Mixed fast <-> full literals persistence (c3..c27 kept across fast)
    // -------------------------------------------------------------------------
    ImageRenderParams fullParams{};
    fullParams.whirlEffect = 40.0f; // Lives in c1; c0 stays {1, 0, 0, 0}
    quadA.render(fullParams, 32, 32, 1280, 720); // Uploads 25 literals once, 3 push regs (c0..c2)
    quadB.render(fastParams, 32, 32, 1280, 720); // Back to fast: c0 unchanged ({1,0,0,0}) -> push skipped!
    quadA.render(fullParams, 32, 32, 1280, 720); // Second full draw: c3..c27 cached, c0..c2 also unchanged -> 0 constants & 0 literals!
    assertStatsInvariants();

    assert(mockGpu().draws == 6);
    assert(mockGpu().literalCalls == 25); // Only uploaded once for both full draws!
    assert(mockGpu().pushCalls == 2);     // Fast draw1 + Full draw3 (draw5 fast c0 matches; draw6 full c0..c2 matches!)
    assert(mockGpu().blendCalls == 1);
    assert(mockGpu().depthCalls == 1);
    assert(mockGpu().rasterCalls == 1);

    // Changing c0 (colorEffect lives in c0.z) must NOT falsely skip push constants
    fullParams.colorEffect = 25.0f;
    quadA.render(fullParams, 32, 32, 1280, 720);
    assert(mockGpu().pushCalls == 3);
    assert(mockGpu().literalCalls == 25); // Literals still cached!

    // -------------------------------------------------------------------------
    // Test 3: fillRect / xsdk_text_draw invalidates shader/fixed/tex0/c0 while preserving c3..c27
    // -------------------------------------------------------------------------
    renderer.drawBox(40, 20, 100, 100, 255, 0, 0, 255);
    const uint64_t litsBefore = mockGpu().literalCalls;
    const uint64_t pushBefore = mockGpu().pushCalls;
    const uint64_t blendBefore = mockGpu().blendCalls;
    const uint64_t texBefore = mockGpu().textureCalls;

    quadA.render(fullParams, 32, 32, 1280, 720); // Must rebind shader, c0..c2, blend/depth/raster, tex0, STILL skip c3..c27!
    assertStatsInvariants();
    assert(mockGpu().literalCalls == litsBefore);   // c3..c27 survived xsdk_text_draw!
    assert(mockGpu().pushCalls == pushBefore + 1);  // c0 was corrupted by text_draw -> must re-upload!
    assert(mockGpu().blendCalls == blendBefore + 1);
    assert(mockGpu().textureCalls == texBefore + 1);
    assert(std::abs(mockGpu().psConsts[0][0] - 1.0f) < 1e-6f);
    assert(mockGpu().texValid && mockGpu().tex.address != 0);

    // UI clips must survive box fills, textured text/images, and target changes.
    renderer.setClip(50, 60, 100, 80);
    assert(mockGpu().scissor[0] == 50 && mockGpu().scissor[1] == 60);
    assert(mockGpu().scissor[2] == 100 && mockGpu().scissor[3] == 80);
    renderer.drawBox(200, 200, 100, 100, 255, 255, 255, 255);
    assert(mockGpu().scissor[0] == 50 && mockGpu().scissor[1] == 60);
    assert(mockGpu().scissor[2] == 100 && mockGpu().scissor[3] == 80);
    quadA.render(fastParams, 32, 32, 1280, 720);
    assert(mockGpu().scissor[0] == 50 && mockGpu().scissor[2] == 100);
    renderer.setClip(-10, -20, 30, 40);
    assert(mockGpu().scissor[0] == 0 && mockGpu().scissor[1] == 0);
    assert(mockGpu().scissor[2] == 20 && mockGpu().scissor[3] == 20);
    renderer.setClip(1270, 710, 100, 100);
    assert(mockGpu().scissor[2] == 10 && mockGpu().scissor[3] == 10);
    renderer.setClip(0, 0, -1, -1);
    assert(mockGpu().scissor[2] == 0 && mockGpu().scissor[3] == 0);
    renderer.setClip(2147483640, 2147483640, 100, 100);
    assert(mockGpu().scissor[0] == 1280 && mockGpu().scissor[1] == 720);
    assert(mockGpu().scissor[2] == 0 && mockGpu().scissor[3] == 0);
    renderer.setClip(200, 200, 200, 200);
    renderer.setRenderTarget(nullptr, 256, 256);
    assert(mockGpu().scissor[0] == 200 && mockGpu().scissor[2] == 56);
    renderer.clearRenderTarget();
    assert(mockGpu().scissor[0] == 200 && mockGpu().scissor[2] == 200);
    renderer.clearClip();
    assert(mockGpu().scissor[0] == 0 && mockGpu().scissor[1] == 0);
    assert(mockGpu().scissor[2] == 1280 && mockGpu().scissor[3] == 720);

    // -------------------------------------------------------------------------
    // Test 4: setRenderTarget / clearRenderTarget invalidates target fixed state
    // -------------------------------------------------------------------------
    const uint64_t depthBeforeTarget = mockGpu().depthCalls;
    const uint64_t rasterBeforeTarget = mockGpu().rasterCalls;
    XsdkTexture rt{};
    xsdk_texture_create(&rt, XSDK_FORMAT_R8G8B8A8, 256, 256, 1, false);
    renderer.setRenderTarget(&rt, 256, 256);
    quadB.render(fastParams, 32, 32, 256, 256);
    assert(mockGpu().depthCalls == depthBeforeTarget + 1);
    assert(mockGpu().rasterCalls == rasterBeforeTarget + 1);
    renderer.clearRenderTarget();
    xsdk_texture_free(&rt);

    // -------------------------------------------------------------------------
    // Test 5: Destroying a cached quad invalidates tex0 even if later freed/rebound
    // -------------------------------------------------------------------------
    {
        std::unique_ptr<TexturedQuadXbox360> quadTemp = std::make_unique<TexturedQuadXbox360>(img, 1280, 720, false);
        const uint64_t tBefore = mockGpu().textureCalls;
        quadTemp->render(fastParams, 32, 32, 1280, 720);
        assert(mockGpu().textureCalls == tBefore + 1);
    } // ~TexturedQuadXbox360() invalidates tex0!
    // Re-binding quadB after quadTemp was destroyed:
    const uint64_t tAfterDestroy = mockGpu().textureCalls;
    quadB.render(fastParams, 32, 32, 1280, 720);
    assert(mockGpu().textureCalls == tAfterDestroy + 1);

    // -------------------------------------------------------------------------
    // Test 6: Pen pass, penClear invalidation, and frame swap full invalidation
    // -------------------------------------------------------------------------
    renderer.initPen();
    renderer.penClear();
    renderer.renderPenLayer();
    assertStatsInvariants();

    renderer.endFrame(true); // swapBuffers wipes simulated GPU state
    renderer.beginFrame(0, 0, 0, 0);
    const uint64_t litsPreSwap = mockGpu().literalCalls;
    const uint64_t shaderPreSwap = mockGpu().shaderCalls;
    quadA.render(fullParams, 32, 32, 1280, 720); // Must re-upload everything including all 25 literals!
    assert(mockGpu().shaderCalls == shaderPreSwap + 1);
    assert(mockGpu().literalCalls == litsPreSwap + 25);
    assertStatsInvariants();
    renderer.endFrame(true);

    // -------------------------------------------------------------------------
    // Test 7: Shutdown log emits extended Stage 3 [XenosStats:shutdown] summary
    // -------------------------------------------------------------------------
    renderer.~Renderer_Xbox360();
    bool sawStats = false;
    for (const auto &line : Log::logs()) {
        if (line.find("[XenosStats:shutdown]") != std::string::npos) {
            assert(line.find("shaders=") != std::string::npos);
            assert(line.find("skip=") != std::string::npos);
            assert(line.find("lit=") != std::string::npos);
            assert(line.find("xsdk(dw=") != std::string::npos);
            sawStats = true;
        }
    }
    assert(sawStats);
    new (&renderer) Renderer_Xbox360(); // placement re-construct so stack dtor is valid
    Render::globalRenderer = nullptr;

    // -------------------------------------------------------------------------
    // Test 8: Command-ring dword savings comparison on mixed sprite frame
    // -------------------------------------------------------------------------
    renderer.beginFrame(0, 0, 0, 0);
    xbox360GpuStats().reset();
    mockGpu().resetCounters();
    for (int i = 0; i < 60; ++i) {
        if ((i % 2) == 0) {
            quadA.render(fastParams, 32, 32, 1280, 720);
        } else {
            quadB.render(fullParams, 32, 32, 1280, 720);
        }
    }
    renderer.endFrame(true);
    assertStatsInvariants();
    const auto &s = xbox360GpuStats();
    // 30 full draws requested 30*25 = 750 literal regs, uploaded only 25 (saved 725 regs)
    assert(s.literalRequests == 30 && s.literalUploads == 1 && s.literalRegisters == 25 && s.literalRegistersSkipped == 725);
    // 60 draws requested 180 fixed states, uploaded only 3 (blend, depth, raster on draw 0) -> saved 177
    assert(s.stateRequests >= 180 && s.stateChanges == 3 && s.stateSkipped >= 177);
    // Uncached 60 alternating fast/full draws emits >17,200 ring dwords (~13,500 literals + ~1,140 fixed states + ...).
    // With alternating c0 (fullParams has colorEffect=25), push still runs 60x (~1,080 dw) while caching
    // cuts literals to 1 upload (450 dw) and fixed states to 3 calls (19 dw), keeping total <= 3,500 dw.
    assert(mockGpu().xsdkDwords > 1000 && mockGpu().xsdkDwords <= 3500);

    // Texture equality must use emitted descriptors, not padding in SDK structs.
    XenosStateCache isolated;
    XsdkTexture descriptor{};
    descriptor.fetch[0] = 123;
    XsdkSamplerState sampler{};
    assert(isolated.bindTexture0(&descriptor, &sampler));
    const uint64_t binds = mockGpu().textureCalls;
    auto *raw = reinterpret_cast<unsigned char *>(&descriptor);
    const size_t paddingStart = offsetof(XsdkTexture, tiled) + sizeof(descriptor.tiled);
    assert(paddingStart < offsetof(XsdkTexture, fetch));
    std::memset(raw + paddingStart, 0xA5, offsetof(XsdkTexture, fetch) - paddingStart);
    assert(!isolated.bindTexture0(&descriptor, &sampler));
    assert(mockGpu().textureCalls == binds);
    ++descriptor.fetch[0];
    assert(isolated.bindTexture0(&descriptor, &sampler));
    ++sampler.fetch[0];
    assert(isolated.bindTexture0(&descriptor, &sampler));
    isolated.invalidateTexture(&descriptor);
    assert(isolated.bindTexture0(&descriptor, &sampler));

    return 0;
}
""",
            encoding="utf-8",
        )

        # TexturedQuadXbox360 wrapper header & cpp need slight adjustment? No, include real headers + mock image.hpp first via -I work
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
                str(work / "textured_quad_stub.cpp"),
                str(work / "renderer_stub.cpp"),
                str(work / "test_driver.cpp"),
                "-o",
                str(work / "test_state_cache"),
            ],
            check=True,
        )
        subprocess.run([str(work / "test_state_cache")], check=True)

    print("PASS: Xbox 360 Stage 3 GPU state cache, invalidation boundaries, and telemetry invariants verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
