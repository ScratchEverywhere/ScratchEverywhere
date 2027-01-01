#ifdef ENABLE_MENU
#include <menuManager.hpp>
#endif
#include "costume_shaders_xbox360.hpp"
#include "gpu_state_cache_xbox360.hpp"
#include "gpu_stats_xbox360.hpp"
#include "pen_layout_xbox360.hpp"
#include "pen_shaders_xbox360.hpp"
#include "texture_shaders_xbox360.hpp"
#include "textured_quad_xbox360.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <input.hpp>
#include <log.hpp>
#include <memory_monitor.hpp>
#include <new>
#include <os.hpp>
#include <renderer_xbox360.hpp>
#include <runtime/color.hpp>
#include <runtime/runtime.hpp>
#include <stdexcept>
#include <time.h>
#include <xsdk/gpu.h>
#include <xsdk/text.h>

namespace {
constexpr size_t kMaxPenBatchVerts = 4096;
constexpr float kPi = 3.14159265358979323846f;
constexpr uint64_t kStatsReportIntervalFrames = 300;
constexpr uint64_t kSlowFrameUs = 50000;
constexpr unsigned kMaxSlowFrameLogs = 500;
constexpr double kGpuClockTicksPerUs = 498.75;

uint64_t monotonicUs() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000ULL + static_cast<uint64_t>(now.tv_nsec) / 1000ULL;
}

NTSTATUS timedGpuWait(uint32_t fence, uint32_t timeoutMs) {
    const uint64_t t0 = monotonicUs();
    const NTSTATUS status = xsdk_gpu_wait(fence, timeoutMs);
    const uint64_t t1 = monotonicUs();
    auto &stats = xbox360GpuStats();
    ++stats.gpuWaits;
    if (t1 >= t0) stats.gpuWaitUs += (t1 - t0);
    return status;
}
} // namespace

Renderer_Xbox360::Renderer_Xbox360() {
    xbox360GpuStats().reset();
    xbox360GpuStateCache().reset();
    window = createWindow(1280, 720, "Scratch Everywhere!", WindowingBackends::Xbox360);
    surface_ = static_cast<WindowXbox360 *>(window);
    if (!surface_ || surface_->error) {
        error = surface_ ? *surface_->error : "Xbox 360 window factory returned null";
        return;
    }
    const NTSTATUS status = xsdk_text_open();
    if (!NT_SUCCESS(status)) {
        error = "xsdk_text_open failed: " + std::to_string(static_cast<uint32_t>(status));
        return;
    }
    textOpen_ = true;
    frameClocks_ = xsdk_gpu_alloc(uint32_t(kGpuClockSlots * 2 * XSDK_GPU_CLOCK_WORDS * sizeof(uint32_t)));
    if (frameClocks_) {
        for (size_t i = 0; i < kGpuClockSlots * 2 * XSDK_GPU_CLOCK_WORDS; ++i)
            frameClocks_[i] = 0;
    }
    XsdkGpuStats baseGpu{};
    xsdk_gpu_stats(&baseGpu);
    lastXsdkWaits_ = baseGpu.waits;
    lastXsdkWaitedUs_ = baseGpu.waited_us;
    lastXsdkDwords_ = baseGpu.dwords;
    lastXsdkKicks_ = baseGpu.kicks;
    Log::log("Xbox 360 renderer initialized");
}
Renderer_Xbox360::~Renderer_Xbox360() {
    if (hasFrameBegan) endFrame(false);
    harvestGpuFrameClocks();
    if (xbox360GpuStats().frames > lastReportedFrames_) {
        logGpuStatsSummary("shutdown");
    }
    destroySpeechManager();
    releasePen();
    releaseUi();
    TexturedQuadXbox360::collectRetired(true);
    xbox360GpuStateCache().reset();
    if (frameClocks_) {
        if (NT_SUCCESS(timedGpuWait(xsdk_gpu_fence(), 5000))) {
            xsdk_gpu_free(frameClocks_);
        }
        frameClocks_ = nullptr;
    }
    if (textOpen_) xsdk_text_close();
    delete window;
    window = nullptr;
    Log::log("Xbox 360 renderer shutdown complete");
}
void Renderer_Xbox360::harvestGpuFrameClocks() {
    if (!frameClocks_) return;
    XsdkGpuStats gpu{};
    xsdk_gpu_stats(&gpu);
    auto &stats = xbox360GpuStats();
    for (size_t i = 0; i < kGpuClockSlots; ++i) {
        if (!clockPending_[i]) continue;
        if (static_cast<int32_t>(gpu.swap_fence_landed - clockSwapFences_[i]) < 0) continue;
        volatile const uint32_t *const base = frameClocks_ + i * 2 * XSDK_GPU_CLOCK_WORDS;
        const uint64_t startClk = xsdk_gpu_clock_value(base);
        const uint64_t endClk = xsdk_gpu_clock_value(base + XSDK_GPU_CLOCK_WORDS);
        if (endClk >= startClk) {
            stats.gpuDrawUs += static_cast<uint64_t>(double(endClk - startClk) / kGpuClockTicksPerUs);
            ++stats.gpuMeasuredFrames;
        }
        clockPending_[i] = false;
    }
}
void Renderer_Xbox360::logGpuStatsSummary(const char *reason) {
    const auto &s = xbox360GpuStats();
    XsdkGpuStats gpu{};
    xsdk_gpu_stats(&gpu);
    char line[512];
    snprintf(line, sizeof line,
             "[XenosStats:%s] frames=%llu draws=%llu (fast=%llu full=%llu penQ=%llu penB=%llu) shaders=%llu/%llu(skip=%llu) const=%llu/%llu(%llu/%llur) lit=%llu/%llu(%llu/%llur) state=%llu/%llu(skip=%llu) tex=%llu/%llu(skip=%llu) up=%llu res=%llu wait=%llu/%lluus cpuPrepUs=%llu gpuDrawUs=%llu/%lluf xsdk(dw=%llu k=%u w=%u/%lluus)",
             reason,
             static_cast<unsigned long long>(s.frames),
             static_cast<unsigned long long>(s.drawCalls),
             static_cast<unsigned long long>(s.fastQuadDraws),
             static_cast<unsigned long long>(s.fullQuadDraws),
             static_cast<unsigned long long>(s.penQuadDraws),
             static_cast<unsigned long long>(s.penBatchDraws),
             static_cast<unsigned long long>(s.shaderSwitches),
             static_cast<unsigned long long>(s.shaderRequests),
             static_cast<unsigned long long>(s.shaderSkipped),
             static_cast<unsigned long long>(s.constantUploads),
             static_cast<unsigned long long>(s.constantRequests),
             static_cast<unsigned long long>(s.constantRegisters),
             static_cast<unsigned long long>(s.constantRegistersRequested),
             static_cast<unsigned long long>(s.literalUploads),
             static_cast<unsigned long long>(s.literalRequests),
             static_cast<unsigned long long>(s.literalRegisters),
             static_cast<unsigned long long>(s.literalRegistersRequested),
             static_cast<unsigned long long>(s.stateChanges),
             static_cast<unsigned long long>(s.stateRequests),
             static_cast<unsigned long long>(s.stateSkipped),
             static_cast<unsigned long long>(s.textureBindings),
             static_cast<unsigned long long>(s.textureRequests),
             static_cast<unsigned long long>(s.textureSkipped),
             static_cast<unsigned long long>(s.textureUploads),
             static_cast<unsigned long long>(s.resolves),
             static_cast<unsigned long long>(s.gpuWaits),
             static_cast<unsigned long long>(s.gpuWaitUs),
             static_cast<unsigned long long>(s.cpuPrepUs),
             static_cast<unsigned long long>(s.gpuDrawUs),
             static_cast<unsigned long long>(s.gpuMeasuredFrames),
             static_cast<unsigned long long>(gpu.dwords - lastXsdkDwords_),
             static_cast<unsigned>(gpu.kicks - lastXsdkKicks_),
             static_cast<unsigned>(gpu.waits - lastXsdkWaits_),
             static_cast<unsigned long long>(gpu.waited_us - lastXsdkWaitedUs_));
    Log::log(line);
    MemoryMonitor::logStats(reason);
    lastReportedFrames_ = s.frames;
}
/// Logs where a frame that took too long spent its time. "other" is everything outside drawing and presenting, and the
/// times after it say how much of it was scripts, the costumes and sounds they loaded, and the stats overlay.
void Renderer_Xbox360::reportSlowFrame(uint64_t presentUs) {
    const auto &s = xbox360GpuStats();
    const FrameMark now{monotonicUs(), s.cpuPrepUs, s.gpuWaitUs, s.textureUploads, xbox360FrameTimes};
    const FrameMark last = lastFrame_;
    lastFrame_ = now;
    if (last.endUs == 0 || now.endUs - last.endUs < kSlowFrameUs || slowFrameLogs_ >= kMaxSlowFrameLogs) return;
    ++slowFrameLogs_;
    const uint64_t total = now.endUs - last.endUs;
    const uint64_t prep = now.prepUs - last.prepUs, wait = now.waitUs - last.waitUs;
    const uint64_t known = prep + wait + presentUs;
    const auto ms = [](uint64_t us) { return static_cast<double>(us) / 1000.0; };
    const auto &t = now.times, &u = last.times;
    char line[320];
    snprintf(line, sizeof line, "[SlowFrame] frame=%llu total=%.1fms draw=%.1f gpuWait=%.1f present=%.1f other=%.1f uploads=%llu scripts=%.1f costumes=%.1f/%llu sounds=%.1f/%llu overlay=%.1f",
             static_cast<unsigned long long>(s.frames), ms(total), ms(prep), ms(wait), ms(presentUs),
             ms(total > known ? total - known : 0), static_cast<unsigned long long>(now.uploads - last.uploads),
             ms(t.scriptsUs - u.scriptsUs), ms(t.costumesUs - u.costumesUs), static_cast<unsigned long long>(t.costumes - u.costumes),
             ms(t.soundsUs - u.soundsUs), static_cast<unsigned long long>(t.sounds - u.sounds), ms(t.overlayUs - u.overlayUs));
    Log::log(line);
}
void Renderer_Xbox360::beginFrame(int, int r, int g, int b) {
    // Menus submit both logical screens before endFrame on single-display backends.
    if (hasFrameBegan) return;
    if (penTargetActive_) {
        xsdk_gpu_resolve_texture(&penTexture_, 0x00000000);
        xbox360GpuStateCache().invalidateTargetAndTexture(&penTexture_);
        ++xbox360GpuStats().resolves;
        penTargetActive_ = false;
        penReadbackDirty_ = true;
    }
    if (!surface_->beginFrame()) {
        if (surface_->error) error = *surface_->error;
        Log::logWarning("Renderer_Xbox360::beginFrame failed");
        return;
    }
    harvestGpuFrameClocks();
    static bool loggedFirstFrame = false;
    if (!loggedFirstFrame) {
        loggedFirstFrame = true;
        Log::log("Renderer_Xbox360: first frame begun (" + std::to_string(getWidth()) + "x" +
                 std::to_string(getHeight()) + ")");
    }
    clipEnabled_ = false;
    edgeSmoothing_ = false;
    background_ = 0xFF000000u | (uint32_t(std::clamp(r, 0, 255)) << 16) |
                  (uint32_t(std::clamp(g, 0, 255)) << 8) | uint32_t(std::clamp(b, 0, 255));
    xsdk_gpu_set_target(getWidth(), getHeight());
    // Resolve clears after copying: discard this copy to initialize the current frame.
    xsdk_gpu_resolve(surface_->frameAddress(), getWidth(), getHeight(), background_);
    ++xbox360GpuStats().resolves;
    xsdk_gpu_set_target(getWidth(), getHeight());
    xbox360GpuStateCache().invalidateAll();
    if (frameClocks_ && !clockPending_[clockSlot_]) {
        volatile uint32_t *const slotBase = frameClocks_ + clockSlot_ * 2 * XSDK_GPU_CLOCK_WORDS;
        xsdk_gpu_write_clock(xsdk_gpu_address(slotBase), false);
        frameClockOpen_ = true;
    } else {
        frameClockOpen_ = false;
    }
    hasFrameBegan = true;
}
void Renderer_Xbox360::endFrame(bool) {
    if (!hasFrameBegan) return;
    const size_t activeClockSlot = clockSlot_;
    const bool recordEndClock = frameClockOpen_ && frameClocks_;
    if (recordEndClock) {
        volatile uint32_t *const endBase = frameClocks_ + activeClockSlot * 2 * XSDK_GPU_CLOCK_WORDS + XSDK_GPU_CLOCK_WORDS;
        xsdk_gpu_write_clock(xsdk_gpu_address(endBase), true);
        frameClockOpen_ = false;
    }
    xsdk_gpu_resolve(surface_->frameAddress(), getWidth(), getHeight(), background_);
    ++xbox360GpuStats().resolves;
    const uint64_t presentStartUs = monotonicUs();
    surface_->swapBuffers();
    const uint64_t presentUs = monotonicUs() - presentStartUs;
    TexturedQuadXbox360::collectRetired(false);
    xbox360GpuStateCache().invalidateAll();
    if (recordEndClock) {
        XsdkGpuStats gpu{};
        xsdk_gpu_stats(&gpu);
        clockSwapFences_[activeClockSlot] = gpu.swap_fence;
        clockPending_[activeClockSlot] = true;
        clockSlot_ = (clockSlot_ + 1) % kGpuClockSlots;
    }
    auto &stats = xbox360GpuStats();
    ++stats.frames;
    if (stats.frames - lastReportedFrames_ >= kStatsReportIntervalFrames) {
        harvestGpuFrameClocks();
#ifdef SE_TRACE_LOG_HOST
        Log::pollNetworkTrace();
#endif
        logGpuStatsSummary("interval");
    }
    reportSlowFrame(presentUs);
    hasFrameBegan = false;
}
void Renderer_Xbox360::fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!hasFrameBegan) {
        Log::logError("Xbox 360 drawBox requires beginFrame");
        return;
    }
    if (w <= 0 || h <= 0 || a == 0) return;
    int left = std::max(0, x), top = std::max(0, y);
    int right = int(std::min<int64_t>(getWidth(), int64_t(x) + w));
    int bottom = int(std::min<int64_t>(getHeight(), int64_t(y) + h));
    if (clipEnabled_) {
        left = std::max(left, clipX_);
        top = std::max(top, clipY_);
        right = int(std::min<int64_t>(right, int64_t(clipX_) + std::max(0, clipWidth_)));
        bottom = int(std::min<int64_t>(bottom, int64_t(clipY_) + std::max(0, clipHeight_)));
    }
    if (left >= right || top >= bottom) return;
    const uint32_t argb = (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
    auto &cache = xbox360GpuStateCache();
    cache.bindScissor(left, top, right - left, bottom - top);
    // Fill with the SDK's full-block glyph, clipped to exact box bounds. This uses
    // its existing GPU text shaders and avoids an unrelated shader compiler dependency.
    const int columns = (right - left + 79) / 80;
    std::string blocks;
    for (int i = 0; i < columns; ++i)
        blocks += "\u2588";
    for (int row = top; row < bottom; row += 160)
        xsdk_text_draw(left, row, 8, argb, blocks.c_str());
    cache.invalidateAfterTextDraw();
    applyClip();
}
void Renderer_Xbox360::applyClip() {
    int left = 0, top = 0, right = getWidth(), bottom = getHeight();
    if (clipEnabled_) {
        left = int(std::clamp<int64_t>(clipX_, 0, getWidth()));
        top = int(std::clamp<int64_t>(clipY_, 0, getHeight()));
        right = int(std::clamp<int64_t>(int64_t(clipX_) + std::max(0, clipWidth_), left, getWidth()));
        bottom = int(std::clamp<int64_t>(int64_t(clipY_) + std::max(0, clipHeight_), top, getHeight()));
    }
    xbox360GpuStateCache().bindScissor(left, top, right - left, bottom - top);
}
void Renderer_Xbox360::setClip(int x, int y, int w, int h) {
    clipEnabled_ = true;
    clipX_ = x;
    clipY_ = y;
    clipWidth_ = w;
    clipHeight_ = h;
    applyClip();
}
void Renderer_Xbox360::clearClip() {
    clipEnabled_ = false;
    applyClip();
}
bool Renderer_Xbox360::initUi() {
    if (uiVertices_) return true;
    auto fail = [this](const char *message) {
        Log::logError(message);
        xsdk_gpu_free(uiVertices_);
        uiVertices_ = nullptr;
        xsdk_shader_free(&uiFrag_);
        xsdk_shader_free(&uiVert_);
        return false;
    };
    if (!NT_SUCCESS(xsdk_shader_load(&uiVert_, pen_vert.container, pen_vert.container_bytes)) ||
        !NT_SUCCESS(xsdk_shader_load(&uiFrag_, pen_frag.container, pen_frag.container_bytes)))
        return fail("Xbox 360 UI shader load failed");
    XsdkVertexElement layout[2]{};
    layout[0].usage = XSDK_USAGE_POSITION;
    layout[0].format = XSDK_VERTEX_FLOAT4;
    layout[1].usage = XSDK_USAGE_COLOR;
    layout[1].format = XSDK_VERTEX_FLOAT4;
    layout[1].offset_bytes = 16;
    const uint32_t stride = sizeof(xbox360_ui::Vertex);
    if (!NT_SUCCESS(xsdk_shader_set_vertex_layout(&uiVert_, layout, 2, &stride)))
        return fail("Xbox 360 UI vertex layout failed");
    XsdkBlend blend{};
    blend.color_source = XSDK_BLEND_SRC_ALPHA;
    blend.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.alpha_source = XSDK_BLEND_ONE;
    blend.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.color_op = blend.alpha_op = XSDK_BLEND_OP_ADD;
    blend.write_mask = XSDK_WRITE_ALL;
    xsdk_gpu_blend_state(&uiBlend_, &blend);
    XsdkDepthStencil depth{};
    xsdk_gpu_depth_stencil_state(&uiDepth_, &depth);
    XsdkRaster raster{};
    raster.cull = XSDK_CULL_NONE;
    xsdk_gpu_raster_state(&uiRaster_, &raster);
    uiVertices_ = xsdk_gpu_alloc(kUiSlots * kUiMaxVertices * stride);
    if (!uiVertices_) return fail("Xbox 360 UI vertex allocation failed");
    return true;
}
void Renderer_Xbox360::releaseUi() {
    if (!uiVertices_) return;
    if (!NT_SUCCESS(timedGpuWait(xsdk_gpu_fence(), 5000))) {
        Log::logError("UI GPU wait failed; retaining resources until title termination");
        return;
    }
    xbox360GpuStateCache().invalidateShaders();
    xsdk_gpu_free(uiVertices_);
    uiVertices_ = nullptr;
    xsdk_shader_free(&uiFrag_);
    xsdk_shader_free(&uiVert_);
}
void Renderer_Xbox360::drawUiMesh(const std::vector<xbox360_ui::Vertex> &vertices) {
    if (!hasFrameBegan) {
        Log::logError("Xbox 360 UI drawing requires beginFrame");
        return;
    }
    if (vertices.empty()) return;
    if (vertices.size() > kUiMaxVertices) {
        Log::logError("Xbox 360 UI mesh exceeds vertex capacity");
        return;
    }
    if (!initUi()) return;
    if (uiUsed_[uiSlot_] && !xsdk_gpu_fence_done(uiFences_[uiSlot_]) && !NT_SUCCESS(timedGpuWait(uiFences_[uiSlot_], 5000))) {
        Log::logError("Xbox 360 UI vertex ring fence timed out");
        return;
    }
    const size_t bytes = vertices.size() * sizeof(xbox360_ui::Vertex);
    volatile uint32_t *slot = uiVertices_ + uiSlot_ * kUiMaxVertices * (sizeof(xbox360_ui::Vertex) / 4);
    for (size_t i = 0; i < bytes / 4; ++i) {
        uint32_t word;
        memcpy(&word, reinterpret_cast<const uint8_t *>(vertices.data()) + i * 4, 4);
        slot[i] = word;
    }
    __asm__ volatile("sync" ::: "memory");
    xsdk_gpu_invalidate(xsdk_gpu_address(slot), bytes);
    auto &cache = xbox360GpuStateCache();
    cache.bindShaders(&uiVert_, &uiFrag_);
    cache.bindBlend(&uiBlend_);
    cache.bindDepthStencil(&uiDepth_);
    cache.bindRaster(&uiRaster_);
    applyClip();
    xsdk_gpu_set_vertices(0, xsdk_gpu_address(slot), uint32_t(bytes));
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, uint32_t(vertices.size()));
    ++xbox360GpuStats().drawCalls;
    uiFences_[uiSlot_] = xsdk_gpu_fence();
    uiUsed_[uiSlot_] = true;
    uiSlot_ = (uiSlot_ + 1) % kUiSlots;
}
void Renderer_Xbox360::setEdgeSmoothing(bool enabled) {
    edgeSmoothing_ = enabled;
}
void Renderer_Xbox360::drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (w <= 0 || h <= 0 || a == 0) return;
    drawUiMesh(xbox360_ui::mesh(xbox360_ui::outline(w, h, x, y, {}, angleDeg), getWidth(), getHeight(), r, g, b, a, edgeSmoothing_));
}
void Renderer_Xbox360::drawBox(int w, int h, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (edgeSmoothing_ && w > 0 && h > 0) {
        // Preserve the integer-centered bounds of the existing box API.
        drawUiMesh(xbox360_ui::mesh(xbox360_ui::outline(w, h, x + (w % 2) * 0.5f, y + (h % 2) * 0.5f, {}), getWidth(), getHeight(), r, g, b, a, true));
        return;
    }
    fillRect(x - w / 2, y - h / 2, w, h, r, g, b, a);
}
int Renderer_Xbox360::getWidth() { return targetWidth_ > 0 ? targetWidth_ : surface_->getWidth(); }
int Renderer_Xbox360::getHeight() { return targetHeight_ > 0 ? targetHeight_ : surface_->getHeight(); }
float Renderer_Xbox360::getPixelDensity() { return 1.0f; }
bool Renderer_Xbox360::appShouldRun() {
    surface_->pollEvents();
    return !OS::toExit && !surface_->shouldClose();
}
void Renderer_Xbox360::releasePen() {
    if (!penInitialized_ && !penQuadVerts_ && !penDrawVerts_) return;
    if (!NT_SUCCESS(timedGpuWait(xsdk_gpu_fence(), 5000))) {
        Log::logError("Pen GPU wait failed; retaining pen resources until title termination");
        penInitialized_ = false;
        return;
    }
    xsdk_gpu_free(penQuadVerts_);
    penQuadVerts_ = nullptr;
    xsdk_gpu_free(penDrawVerts_);
    penDrawVerts_ = nullptr;
    xsdk_shader_free(&penFrag_);
    xsdk_shader_free(&penVert_);
    xsdk_shader_free(&penTexFrag_);
    xsdk_shader_free(&penTexVert_);
    xbox360GpuStateCache().invalidateTexture(&penTexture_);
    xbox360GpuStateCache().invalidateShaders();
    xsdk_texture_free(&penTexture_);
    penVerts_.clear();
    penReadback_.clear();
    penReadbackDirty_ = true;
    penReadbackRowStart_ = 0;
    penReadbackRowEnd_ = -1;
    penInitialized_ = false;
    penTargetActive_ = false;
    for (bool &used : penQuadUsed_)
        used = false;
    penQuadSlot_ = 0;
    for (bool &used : penDrawUsed_)
        used = false;
    penDrawSlot_ = 0;
}

bool Renderer_Xbox360::initPen() {
    if (penInitialized_) return true;
    const auto penDims = xbox360_pen::computePenDimensions(
        Scratch::projectWidth,
        Scratch::projectHeight,
        surface_->getWidth(),
        surface_->getHeight(),
        Scratch::hqpen,
        int(XSDK_TEXTURE_MAX_SIZE));
    const int penW = penDims.width;
    const int penH = penDims.height;

    if (!NT_SUCCESS(xsdk_texture_create(&penTexture_, XSDK_FORMAT_R8G8B8A8, penW, penH, 1, true))) {
        Log::logError("Xbox 360 pen texture creation failed");
        return false;
    }
    xsdk_texture_base_at_corner(&penTexture_);
    if (!NT_SUCCESS(xsdk_shader_load(&penVert_, pen_vert.container, pen_vert.container_bytes)) ||
        !NT_SUCCESS(xsdk_shader_load(&penFrag_, pen_frag.container, pen_frag.container_bytes)) ||
        !NT_SUCCESS(xsdk_shader_load(&penTexVert_, texture_vertex_shader, sizeof texture_vertex_shader)) ||
        !NT_SUCCESS(xsdk_shader_load(&penTexFrag_, costume_fast_frag.container, costume_fast_frag.container_bytes))) {
        Log::logError("Xbox 360 pen shader load failed");
        releasePen();
        return false;
    }

    XsdkVertexElement penLayout[2]{};
    penLayout[0].usage = XSDK_USAGE_POSITION;
    penLayout[0].format = XSDK_VERTEX_FLOAT4;
    penLayout[1].usage = XSDK_USAGE_COLOR;
    penLayout[1].format = XSDK_VERTEX_FLOAT4;
    penLayout[1].offset_bytes = 16;
    const uint32_t penStride = sizeof(PenVertex);
    if (!NT_SUCCESS(xsdk_shader_set_vertex_layout(&penVert_, penLayout, 2, &penStride))) {
        releasePen();
        return false;
    }

    XsdkVertexElement texLayout[2]{};
    texLayout[0].usage = XSDK_USAGE_POSITION;
    texLayout[0].format = XSDK_VERTEX_FLOAT4;
    texLayout[1].usage = XSDK_USAGE_TEXCOORD;
    texLayout[1].format = XSDK_VERTEX_FLOAT2;
    texLayout[1].offset_bytes = 16;
    const uint32_t texStride = 24;
    if (!NT_SUCCESS(xsdk_shader_set_vertex_layout(&penTexVert_, texLayout, 2, &texStride))) {
        releasePen();
        return false;
    }

    XsdkSampler sampler{};
    // Match GLCore's nearest-neighbor pen sampling so 480x360 pen curves and stamps stay crisp on 720p.
    sampler.mag_filter = sampler.min_filter = XSDK_FILTER_POINT;
    sampler.mip_filter = XSDK_FILTER_POINT;
    sampler.address_u = sampler.address_v = XSDK_ADDRESS_CLAMP;
    xsdk_texture_sampler_state(&penSampler_, &sampler);

    XsdkSampler pointSampler{};
    pointSampler.mag_filter = pointSampler.min_filter = XSDK_FILTER_POINT;
    pointSampler.mip_filter = XSDK_FILTER_POINT;
    pointSampler.address_u = pointSampler.address_v = XSDK_ADDRESS_CLAMP;
    xsdk_texture_sampler_state(&penPointSampler_, &pointSampler);

    XsdkBlend blend{};
    blend.color_source = XSDK_BLEND_SRC_ALPHA;
    blend.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.alpha_source = XSDK_BLEND_ONE;
    blend.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.color_op = blend.alpha_op = XSDK_BLEND_OP_ADD;
    blend.write_mask = XSDK_WRITE_ALL;
    xsdk_gpu_blend_state(&penBlend_, &blend);

    XsdkBlend blendOpaque{};
    blendOpaque.color_source = XSDK_BLEND_ONE;
    blendOpaque.color_dest = XSDK_BLEND_ZERO;
    blendOpaque.alpha_source = XSDK_BLEND_ONE;
    blendOpaque.alpha_dest = XSDK_BLEND_ZERO;
    blendOpaque.color_op = blendOpaque.alpha_op = XSDK_BLEND_OP_ADD;
    blendOpaque.write_mask = XSDK_WRITE_ALL;
    xsdk_gpu_blend_state(&penBlendOpaque_, &blendOpaque);

    // Drawing into the transparent pen texture leaves its colour multiplied by alpha already.
    XsdkBlend blendComposite = blend;
    blendComposite.color_source = XSDK_BLEND_ONE;
    xsdk_gpu_blend_state(&penBlendComposite_, &blendComposite);

    XsdkDepthStencil depth{};
    xsdk_gpu_depth_stencil_state(&penDepth_, &depth);
    XsdkRaster raster{};
    raster.cull = XSDK_CULL_NONE;
    xsdk_gpu_raster_state(&penRaster_, &raster);

    penQuadVerts_ = xsdk_gpu_alloc(kPenQuadSlots * 6 * 6 * sizeof(float));
    penDrawVerts_ = xsdk_gpu_alloc(kPenDrawSlots * kMaxPenBatchVerts * sizeof(PenVertex));
    if (!penQuadVerts_ || !penDrawVerts_) {
        releasePen();
        return false;
    }

    penW_ = penW;
    penH_ = penH;
    const int projH = Scratch::projectHeight > 0 ? Scratch::projectHeight : 360;
    penScaleY_ = static_cast<float>(penH) / static_cast<float>(projH);
    penInitialized_ = true;
    penVerts_.clear();
    penReadback_.assign(size_t(penW_) * size_t(penH_) * 4, 0);
    penReadbackDirty_ = true;
    penClear();
    Log::log("Renderer_Xbox360::initPen ready: " + std::to_string(penW_) + "x" + std::to_string(penH_) +
             " hqpen=" + std::to_string(Scratch::hqpen ? 1 : 0));
    return true;
}
void Renderer_Xbox360::setRenderTarget(void *renderTarget, int width, int height) {
    if (overrideTarget_ && overrideTarget_ != renderTarget) {
        xsdk_gpu_resolve_texture(overrideTarget_, 0x00000000);
        xbox360GpuStateCache().invalidateTexture(overrideTarget_);
        ++xbox360GpuStats().resolves;
    }
    if (!renderTarget && width <= 0 && height <= 0) {
        clearRenderTarget();
        return;
    }
    if (width <= 0 || height <= 0 || width > int(XSDK_TEXTURE_MAX_SIZE) || height > int(XSDK_TEXTURE_MAX_SIZE)) {
        Log::logError("Invalid Xbox 360 render target dimensions");
        return;
    }
    overrideTarget_ = static_cast<XsdkTexture *>(renderTarget);
    targetWidth_ = width;
    targetHeight_ = height;
    xsdk_gpu_set_target(uint32_t(width), uint32_t(height));
    xbox360GpuStateCache().invalidateTargetState();
    if (clipEnabled_) applyClip();
}
void Renderer_Xbox360::clearRenderTarget() {
    if (overrideTarget_) {
        xsdk_gpu_resolve_texture(overrideTarget_, 0x00000000);
        xbox360GpuStateCache().invalidateTexture(overrideTarget_);
        ++xbox360GpuStats().resolves;
        overrideTarget_ = nullptr;
    }
    targetWidth_ = 0;
    targetHeight_ = 0;
    xsdk_gpu_set_target(uint32_t(surface_->getWidth()), uint32_t(surface_->getHeight()));
    xbox360GpuStateCache().invalidateTargetState();
    if (clipEnabled_) applyClip();
}
bool Renderer_Xbox360::createSpeechManager() {
    if (!speechManager_) speechManager_ = new SpeechManagerXbox360();
    return speechManager_ != nullptr;
}
SpeechManager *Renderer_Xbox360::getSpeechManager() {
    if (!speechManager_) speechManager_ = new SpeechManagerXbox360();
    return speechManager_;
}
void Renderer_Xbox360::destroySpeechManager() {
    delete speechManager_;
    speechManager_ = nullptr;
}
void Renderer_Xbox360::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (w <= 0 || h <= 0) return;
    if (edgeSmoothing_) {
        const std::array<float, 4> corners = {float(radii.topLeft), float(radii.topRight), float(radii.bottomRight), float(radii.bottomLeft)};
        drawUiMesh(xbox360_ui::mesh(xbox360_ui::outline(w, h, x + (w % 2) * 0.5f, y + (h % 2) * 0.5f, corners), getWidth(), getHeight(), r, g, b, a, true));
        return;
    }
    const int boxLeft = x - w / 2;
    const int boxTop = y - h / 2;
    if (radii.isZero()) {
        fillRect(boxLeft, boxTop, w, h, r, g, b, a);
        return;
    }
    float tl = std::max(0, radii.topLeft), tr = std::max(0, radii.topRight);
    float br = std::max(0, radii.bottomRight), bl = std::max(0, radii.bottomLeft);
    float scale = 1.0f;
    if (tl + tr > w) scale = std::min(scale, w / (tl + tr));
    if (bl + br > w) scale = std::min(scale, w / (bl + br));
    if (tl + bl > h) scale = std::min(scale, h / (tl + bl));
    if (tr + br > h) scale = std::min(scale, h / (tr + br));
    tl *= scale;
    tr *= scale;
    br *= scale;
    bl *= scale;
    const auto inset = [](float radius, int row) {
        const float dy = radius - row - 0.5f;
        return dy > 0 ? int(std::ceil(radius - std::sqrt(std::max(0.0f, radius * radius - dy * dy)))) : 0;
    };
    // Coalesce identical scanlines, retaining non-overlapping alpha-blended fills.
    int firstRow = 0, lastLeft = -1, lastRight = -1;
    for (int row = 0; row <= h; ++row) {
        const int left = row < h ? std::max(inset(tl, row), inset(bl, h - 1 - row)) : -1;
        const int right = row < h ? std::max(inset(tr, row), inset(br, h - 1 - row)) : -1;
        if (row > 0 && (left != lastLeft || right != lastRight)) {
            fillRect(boxLeft + lastLeft, boxTop + firstRow, w - lastLeft - lastRight, row - firstRow, r, g, b, a);
            firstRow = row;
        }
        lastLeft = left;
        lastRight = right;
    }
}
void Renderer_Xbox360::renderSprites() {
    if (penInitialized_ && !penVerts_.empty()) {
        flushPen();
    }
    static bool loggedFirstSprites = false;
    if (!loggedFirstSprites) {
        loggedFirstSprites = true;
        Log::log("Renderer_Xbox360::renderSprites first frame: sprites=" +
                 std::to_string(Scratch::sprites.size()) + " project=" +
                 std::to_string(Scratch::projectWidth) + "x" + std::to_string(Scratch::projectHeight));
    }
    // The runtime calls renderSprites directly; unlike menu drawing it owns the
    // complete frame, as the other single-display backends do.
    beginFrame(0, 255, 255, 255);
    if (!hasFrameBegan) return;
    const uint64_t waitStartUs = xbox360GpuStats().gpuWaitUs;
    const uint64_t prepStartUs = monotonicUs();
    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *sprite = *it;
        if (!sprite || !sprite->visible) continue;
        if (sprite->currentCostume < 0 || size_t(sprite->currentCostume) >= sprite->costumes.size()) {
            static unsigned indexLogs = 0;
            if (indexLogs < 8) {
                Log::logError("Invalid Sprite costume index");
                ++indexLogs;
            }
            continue;
        }
        const auto &costume = sprite->costumes[sprite->currentCostume];
        auto found = Scratch::costumeImages.find(costume.fullName);
        if (found == Scratch::costumeImages.end() || !found->second) {
            // Each line is flushed to storage, so never report this every frame.
            static unsigned missingLogs = 0;
            if (missingLogs < 8) {
                Log::logError("Missing Sprite costume: " + costume.fullName);
                ++missingLogs;
            }
            continue;
        }
        auto &image = *found->second;
        sprite->spriteWidth = image.getWidth();
        sprite->spriteHeight = image.getHeight();
        sprite->spriteWidthExact = image.getExactWidth();
        sprite->spriteHeightExact = image.getExactHeight();
        Render::calculateRenderPosition(sprite, costume.isSVG);
        ImageRenderParams p;
        p.x = sprite->renderInfo.renderX;
        p.y = sprite->renderInfo.renderY;
        p.scale = sprite->renderInfo.renderScaleY;
        p.stretchX = std::abs(sprite->stretchX) * 0.01f;
        p.stretchY = std::abs(sprite->stretchY) * 0.01f;
        p.rotation = sprite->renderInfo.renderRotation;
        p.flip = sprite->rotationStyle == Sprite::LEFT_RIGHT && sprite->rotation < 0;
        p.opacity = 1 - std::clamp(sprite->ghostEffect, 0.0, 100.0) * 0.01f;
        p.brightness = sprite->brightnessEffect;
        p.colorEffect = sprite->colorEffect;
        p.fisheyeEffect = sprite->fisheyeEffect;
        p.whirlEffect = sprite->whirlEffect;
        p.pixelateEffect = sprite->pixelateEffect;
        p.mosaicEffect = sprite->mosaicEffect;
        image.render(p);
        if (sprite->isStage && penInitialized_) {
            renderPenLayer();
        }
    }
    // Cover drawing outside the centered project viewport before drawing UI.
    if (Scratch::projectWidth > 0 && Scratch::projectHeight > 0) {
        const double scale = std::min(double(getWidth()) / Scratch::projectWidth, double(getHeight()) / Scratch::projectHeight);
        const int left = int(std::ceil((getWidth() - Scratch::projectWidth * scale) / 2));
        const int top = int(std::ceil((getHeight() - Scratch::projectHeight * scale) / 2));
        if (left > 0) {
            fillRect(0, 0, left, getHeight(), 0, 0, 0, 255);
            fillRect(getWidth() - left, 0, left, getHeight(), 0, 0, 0, 255);
        }
        if (top > 0) {
            fillRect(0, 0, getWidth(), top, 0, 0, 0, 255);
            fillRect(0, getHeight() - top, getWidth(), top, 0, 0, 0, 255);
        }
    }
    if (speechManager_) {
        speechManager_->render();
    }
#ifdef ENABLE_MENU
    MenuManager::render();
#endif
    Render::renderTouchControls();
    const uint64_t prepEndUs = monotonicUs();
    const uint64_t waitDeltaUs = xbox360GpuStats().gpuWaitUs - waitStartUs;
    if (prepEndUs >= prepStartUs) {
        const uint64_t totalPrepUs = prepEndUs - prepStartUs;
        xbox360GpuStats().cpuPrepUs += (totalPrepUs > waitDeltaUs) ? (totalPrepUs - waitDeltaUs) : 0;
    }
    endFrame();
}
void Renderer_Xbox360::drawPenQuad(float x, float y, float w, float h, int sw, int sh, bool opaque) {
    if (penQuadUsed_[penQuadSlot_] && !xsdk_gpu_fence_done(penQuadFences_[penQuadSlot_])) {
        timedGpuWait(penQuadFences_[penQuadSlot_], 5000);
    }
    volatile uint32_t *const slot = penQuadVerts_ + penQuadSlot_ * 36;
    const float x0 = 2.0f * (x - 0.5f) / sw - 1.0f;
    const float y0 = 1.0f - 2.0f * (y - 0.5f) / sh;
    const float x1 = 2.0f * (x + w - 0.5f) / sw - 1.0f;
    const float y1 = 1.0f - 2.0f * (y + h - 0.5f) / sh;
    const float data[6][6] = {
        {x0, y0, 0, 1, 0, 0},
        {x1, y0, 0, 1, 1, 0},
        {x0, y1, 0, 1, 0, 1},
        {x0, y1, 0, 1, 0, 1},
        {x1, y0, 0, 1, 1, 0},
        {x1, y1, 0, 1, 1, 1},
    };
    for (unsigned i = 0; i < sizeof data / 4; ++i) {
        uint32_t word;
        memcpy(&word, reinterpret_cast<const uint8_t *>(data) + i * 4, 4);
        slot[i] = word;
    }
    __asm__ volatile("sync" ::: "memory");
    xsdk_gpu_invalidate(xsdk_gpu_address(slot), sizeof data);

    auto &stats = xbox360GpuStats();
    auto &cache = xbox360GpuStateCache();
    cache.bindShaders(&penTexVert_, &penTexFrag_);
    cache.uploadLiterals(&costume_fast_frag);
    const float effects[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    cache.uploadPixelPush(COSTUME_FAST_FRAG_PUSH, effects, COSTUME_FAST_FRAG_PUSH_REGISTERS);
    cache.bindBlend(opaque ? &penBlendOpaque_ : &penBlendComposite_);
    cache.bindDepthStencil(&penDepth_);
    cache.bindRaster(&penRaster_);
    cache.bindTexture0(&penTexture_, opaque ? &penPointSampler_ : &penSampler_);
    xsdk_gpu_set_vertices(0, xsdk_gpu_address(slot), sizeof data);
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, 6);
    ++stats.penQuadDraws;
    ++stats.drawCalls;
    penQuadFences_[penQuadSlot_] = xsdk_gpu_fence();
    penQuadUsed_[penQuadSlot_] = true;
    penQuadSlot_ = (penQuadSlot_ + 1) % kPenQuadSlots;
}

void Renderer_Xbox360::flushPen() {
    if (!penInitialized_ || penVerts_.empty()) return;
    static unsigned flushLogs = 0;
    if (flushLogs < 8) {
        Log::log("Renderer_Xbox360::flushPen vertices=" + std::to_string(penVerts_.size()));
        ++flushLogs;
    }
    if (!penTargetActive_) {
        xsdk_gpu_set_target(penW_, penH_);
        xbox360GpuStateCache().invalidateTargetState();
        drawPenQuad(0.0f, 0.0f, float(penW_), float(penH_), penW_, penH_, true);
        penTargetActive_ = true;
    }

    size_t offset = 0;
    while (offset < penVerts_.size()) {
        const size_t count = std::min(kMaxPenBatchVerts, penVerts_.size() - offset);
        if (penDrawUsed_[penDrawSlot_] && !xsdk_gpu_fence_done(penDrawFences_[penDrawSlot_])) {
            timedGpuWait(penDrawFences_[penDrawSlot_], 5000);
        }
        volatile uint32_t *const slot = penDrawVerts_ + penDrawSlot_ * kMaxPenBatchVerts * (sizeof(PenVertex) / 4);
        const size_t bytes = count * sizeof(PenVertex);
        const uint32_t *words = reinterpret_cast<const uint32_t *>(penVerts_.data() + offset);
        for (size_t i = 0; i < bytes / 4; ++i) {
            slot[i] = words[i];
        }
        __asm__ volatile("sync" ::: "memory");
        xsdk_gpu_invalidate(xsdk_gpu_address(slot), bytes);

        auto &stats = xbox360GpuStats();
        auto &cache = xbox360GpuStateCache();
        cache.bindShaders(&penVert_, &penFrag_);
        cache.bindBlend(&penBlend_);
        cache.bindDepthStencil(&penDepth_);
        cache.bindRaster(&penRaster_);
        xsdk_gpu_set_vertices(0, xsdk_gpu_address(slot), uint32_t(bytes));
        xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, uint32_t(count));
        ++stats.penBatchDraws;
        ++stats.drawCalls;
        penDrawFences_[penDrawSlot_] = xsdk_gpu_fence();
        penDrawUsed_[penDrawSlot_] = true;
        penDrawSlot_ = (penDrawSlot_ + 1) % kPenDrawSlots;
        offset += count;
    }

    penVerts_.clear();
    penReadbackDirty_ = true;
}

void Renderer_Xbox360::pushPenTri(const PenVertex &a, const PenVertex &b, const PenVertex &c) {
    if (penVerts_.size() + 3 > kMaxPenBatchVerts) flushPen();
    auto toNdc = [this](PenVertex v) {
        v.x = 2.0f * (v.x - 0.5f) / penW_ - 1.0f;
        v.y = 1.0f - 2.0f * (v.y - 0.5f) / penH_;
        v.z = 0.0f;
        v.w = 1.0f;
        return v;
    };
    penVerts_.push_back(toNdc(a));
    penVerts_.push_back(toNdc(b));
    penVerts_.push_back(toNdc(c));
}

void Renderer_Xbox360::pushPenQuad(const PenVertex &v0, const PenVertex &v1, const PenVertex &v2, const PenVertex &v3) {
    pushPenTri(v0, v1, v2);
    pushPenTri(v1, v3, v2);
}

void Renderer_Xbox360::addPenCircle(float cx, float cy, float radius, float r, float g, float b, float a, unsigned segments) {
    const PenVertex center{cx, cy, 0, 1, r, g, b, a};
    for (unsigned i = 0; i < segments; ++i) {
        const float a0 = (2.0f * kPi * i) / segments;
        const float a1 = (2.0f * kPi * (i + 1)) / segments;
        pushPenTri(center,
                   {cx + std::cos(a0) * radius, cy + std::sin(a0) * radius, 0, 1, r, g, b, a},
                   {cx + std::cos(a1) * radius, cy + std::sin(a1) * radius, 0, 1, r, g, b, a});
    }
}

void Renderer_Xbox360::renderPenLayer() {
    if (!penInitialized_) return;
    if (!hasFrameBegan) return;
    const auto vp = xbox360_pen::computeStageViewport(
        Scratch::projectWidth, Scratch::projectHeight, getWidth(), getHeight());
    drawPenQuad(vp.x, vp.y, vp.width, vp.height, getWidth(), getHeight(), false);
}

void Renderer_Xbox360::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    if (!penInitialized_ && !initPen()) return;
    const ColorRGBA col = sprite->penData.color.rgb();
    const float a = std::clamp((100.0f - static_cast<float>(sprite->penData.color.transparency)) / 100.0f, 0.0f, 1.0f);
    const float r = std::clamp(col.r, 0.0f, 255.0f) / 255.0f;
    const float g = std::clamp(col.g, 0.0f, 255.0f) / 255.0f;
    const float b = std::clamp(col.b, 0.0f, 255.0f) / 255.0f;
    const float sx1 = float(x1 * penScaleY_ + penW_ * 0.5);
    const float sy1 = float(-y1 * penScaleY_ + penH_ * 0.5);
    const float sx2 = float(x2 * penScaleY_ + penW_ * 0.5);
    const float sy2 = float(-y2 * penScaleY_ + penH_ * 0.5);
    const double dx = sx2 - sx1, dy = sy2 - sy1;
    const double len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0) return;
    const float halfW = float((sprite->penData.size * 0.5) * penScaleY_);
    const float nx = float((-dy / len) * halfW);
    const float ny = float((dx / len) * halfW);
    pushPenQuad({sx1 + nx, sy1 + ny, 0, 1, r, g, b, a},
                {sx1 - nx, sy1 - ny, 0, 1, r, g, b, a},
                {sx2 + nx, sy2 + ny, 0, 1, r, g, b, a},
                {sx2 - nx, sy2 - ny, 0, 1, r, g, b, a});
}

void Renderer_Xbox360::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    if (!penInitialized_ && !initPen()) return;
    penMoveFast(x1, y1, x2, y2, sprite);
    const ColorRGBA col = sprite->penData.color.rgb();
    const float a = std::clamp((100.0f - static_cast<float>(sprite->penData.color.transparency)) / 100.0f, 0.0f, 1.0f);
    const float r = std::clamp(col.r, 0.0f, 255.0f) / 255.0f;
    const float g = std::clamp(col.g, 0.0f, 255.0f) / 255.0f;
    const float b = std::clamp(col.b, 0.0f, 255.0f) / 255.0f;
    const float sx1 = float(x1 * penScaleY_ + penW_ * 0.5);
    const float sy1 = float(-y1 * penScaleY_ + penH_ * 0.5);
    const float sx2 = float(x2 * penScaleY_ + penW_ * 0.5);
    const float sy2 = float(-y2 * penScaleY_ + penH_ * 0.5);
    const float radius = float((sprite->penData.size * 0.5) * penScaleY_);
    addPenCircle(sx1, sy1, radius, r, g, b, a, 12);
    addPenCircle(sx2, sy2, radius, r, g, b, a, 12);
}

void Renderer_Xbox360::penDotFast(Sprite *sprite) {
    if (!penInitialized_ && !initPen()) return;
    const ColorRGBA col = sprite->penData.color.rgb();
    const float a = std::clamp((100.0f - static_cast<float>(sprite->penData.color.transparency)) / 100.0f, 0.0f, 1.0f);
    const float r = std::clamp(col.r, 0.0f, 255.0f) / 255.0f;
    const float g = std::clamp(col.g, 0.0f, 255.0f) / 255.0f;
    const float b = std::clamp(col.b, 0.0f, 255.0f) / 255.0f;
    const float sx = float(sprite->xPosition * penScaleY_ + penW_ * 0.5);
    const float sy = float(-sprite->yPosition * penScaleY_ + penH_ * 0.5);
    const float halfW = float((sprite->penData.size * 0.5) * penScaleY_);
    pushPenQuad({sx - halfW, sy - halfW, 0, 1, r, g, b, a},
                {sx - halfW, sy + halfW, 0, 1, r, g, b, a},
                {sx + halfW, sy - halfW, 0, 1, r, g, b, a},
                {sx + halfW, sy + halfW, 0, 1, r, g, b, a});
}

void Renderer_Xbox360::penDotAccurate(Sprite *sprite) {
    if (!penInitialized_ && !initPen()) return;
    const ColorRGBA col = sprite->penData.color.rgb();
    const float a = std::clamp((100.0f - static_cast<float>(sprite->penData.color.transparency)) / 100.0f, 0.0f, 1.0f);
    const float r = std::clamp(col.r, 0.0f, 255.0f) / 255.0f;
    const float g = std::clamp(col.g, 0.0f, 255.0f) / 255.0f;
    const float b = std::clamp(col.b, 0.0f, 255.0f) / 255.0f;
    const float sx = float(sprite->xPosition * penScaleY_ + penW_ * 0.5);
    const float sy = float(-sprite->yPosition * penScaleY_ + penH_ * 0.5);
    const float radius = float((sprite->penData.size * 0.5) * penScaleY_);
    addPenCircle(sx, sy, radius, r, g, b, a, 16);
}

void Renderer_Xbox360::penStamp(Sprite *sprite) {
    if (!sprite || (!penInitialized_ && !initPen())) return;
    if (sprite->currentCostume < 0 || size_t(sprite->currentCostume) >= sprite->costumes.size()) return;
    const auto &costume = sprite->costumes[sprite->currentCostume];
    auto found = Scratch::costumeImages.find(costume.fullName);
    if (found == Scratch::costumeImages.end() || !found->second) return;

    flushPen();
    if (!penTargetActive_) {
        xsdk_gpu_set_target(penW_, penH_);
        xbox360GpuStateCache().invalidateTargetState();
        drawPenQuad(0.0f, 0.0f, float(penW_), float(penH_), penW_, penH_, true);
        penTargetActive_ = true;
    }

    auto &image = *found->second;
    sprite->spriteWidth = image.getWidth();
    sprite->spriteHeight = image.getHeight();
    sprite->spriteWidthExact = image.getExactWidth();
    sprite->spriteHeightExact = image.getExactHeight();

    // Compute position and scale in window space before switching Render::getWidth()/getHeight() to penW_ x penH_.
    Render::calculateRenderPosition(sprite, costume.isSVG);
    const auto coords = Scratch::screenToScratchCoords(sprite->renderInfo.renderX, sprite->renderInfo.renderY, getWidth(), getHeight());
    const float projW = float(Scratch::projectWidth > 0 ? Scratch::projectWidth : 480);
    const float projH = float(Scratch::projectHeight > 0 ? Scratch::projectHeight : 360);
    float penX = coords.first + projW * 0.5f;
    float penY = -coords.second + projH * 0.5f;
    float penScale;
    if (Scratch::hqpen) {
        penX *= penScaleY_;
        penY *= penScaleY_;
        penScale = sprite->renderInfo.renderScaleY;
    } else {
        penScale = (sprite->size / 100.0f) / costume.bitmapResolution;
        if (Scratch::bitmapHalfQuality && !costume.isSVG && costume.bitmapResolution == 2) {
            penScale *= 2.0f;
        }
    }

    const bool prevFrameBegan = hasFrameBegan;
    const int prevTargetW = targetWidth_;
    const int prevTargetH = targetHeight_;
    targetWidth_ = penW_;
    targetHeight_ = penH_;
    hasFrameBegan = true;

    ImageRenderParams p;
    p.x = penX;
    p.y = penY;
    p.scale = penScale;
    p.stretchX = std::abs(sprite->stretchX) * 0.01f;
    p.stretchY = std::abs(sprite->stretchY) * 0.01f;
    p.rotation = sprite->renderInfo.renderRotation;
    p.flip = sprite->rotationStyle == Sprite::LEFT_RIGHT && sprite->rotation < 0;
    p.opacity = 1.0f - std::clamp(sprite->ghostEffect, 0.0, 100.0) * 0.01f;
    p.brightness = sprite->brightnessEffect;
    p.colorEffect = sprite->colorEffect;
    p.fisheyeEffect = sprite->fisheyeEffect;
    p.whirlEffect = sprite->whirlEffect;
    p.pixelateEffect = sprite->pixelateEffect;
    p.mosaicEffect = sprite->mosaicEffect;
    image.render(p);
    static unsigned stampLogs = 0;
    if (stampLogs < 8) {
        Log::log("Renderer_Xbox360::penStamp costume=" + costume.fullName +
                 " x=" + std::to_string(int(penX)) + " y=" + std::to_string(int(penY)));
        ++stampLogs;
    }

    targetWidth_ = prevTargetW;
    targetHeight_ = prevTargetH;
    hasFrameBegan = prevFrameBegan;
    penReadbackDirty_ = true;
}

void Renderer_Xbox360::penClear() {
    penVerts_.clear();
    if (!penInitialized_) return;
    xsdk_gpu_set_target(penW_, penH_);
    xsdk_gpu_resolve_texture(&penTexture_, 0x00000000);
    xsdk_gpu_resolve_texture(&penTexture_, 0x00000000);
    xbox360GpuStateCache().invalidateTargetAndTexture(&penTexture_);
    xbox360GpuStats().resolves += 2;
    penTargetActive_ = false;
    if (hasFrameBegan) {
        xsdk_gpu_set_target(uint32_t(getWidth()), uint32_t(getHeight()));
        xbox360GpuStateCache().invalidateTargetState();
    }
    penReadbackDirty_ = true;
}

void Renderer_Xbox360::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    if (!penInitialized_ || penReadback_.empty()) return;
    if (!penVerts_.empty()) flushPen();
    if (penTargetActive_) {
        xsdk_gpu_resolve_texture(&penTexture_, 0x00000000);
        xbox360GpuStateCache().invalidateTargetAndTexture(&penTexture_);
        ++xbox360GpuStats().resolves;
        penTargetActive_ = false;
        penReadbackDirty_ = true;
    }

    const int x0 = std::clamp(int(std::floor(minX * penScaleY_ + penW_ * 0.5f)), 0, penW_ - 1);
    const int x1 = std::clamp(int(std::ceil(maxX * penScaleY_ + penW_ * 0.5f)), 0, penW_ - 1);
    const int y0 = std::clamp(int(std::floor(-maxY * penScaleY_ + penH_ * 0.5f)), 0, penH_ - 1);
    const int y1 = std::clamp(int(std::ceil(-minY * penScaleY_ + penH_ * 0.5f)), 0, penH_ - 1);
    if (x1 < x0 || y1 < y0) {
        penReadbackRowStart_ = 0;
        penReadbackRowEnd_ = -1;
        return;
    }
    if (!penReadbackDirty_ && y0 >= penReadbackRowStart_ && y1 <= penReadbackRowEnd_) return;
    if (!NT_SUCCESS(timedGpuWait(xsdk_gpu_fence(), 5000))) {
        Log::logWarning("Pen readback GPU wait failed");
        return;
    }
    const uint32_t rowCount = uint32_t(y1 - y0 + 1);
    const uint32_t rowBytes = uint32_t(penW_) * 4;
    xsdk_texture_download_rows(&penTexture_, 0, uint32_t(y0), rowCount,
                               penReadback_.data() + size_t(y0) * rowBytes, rowBytes);
    penReadbackRowStart_ = y0;
    penReadbackRowEnd_ = y1;
    penReadbackDirty_ = false;
}

bool Renderer_Xbox360::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    if (!penInitialized_ || penReadback_.empty()) return false;
    const auto pt = xbox360_pen::scratchToPenPixel(x, y, penScaleY_, penW_, penH_);
    const int px = pt.x;
    const int py = pt.y;
    if (px < 0 || py < 0 || px >= penW_ || py >= penH_) return false;
    if (py < penReadbackRowStart_ || py > penReadbackRowEnd_) return false;

    const uint8_t *pixel = penReadback_.data() + (size_t(py) * size_t(penW_) + size_t(px)) * 4;
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    a = pixel[3];
    return a != 0;
}
