#include "costume_shader_select_xbox360.hpp"
#include "costume_shaders_xbox360.hpp"
#include "gpu_state_cache_xbox360.hpp"
#include "gpu_stats_xbox360.hpp"
#include "texture_shaders_xbox360.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <log.hpp>
#include <new>
#include <textured_quad_xbox360.hpp>
#include <time.h>

static nonstd::expected<void, std::string> checked(NTSTATUS status, const char *operation) {
    if (!NT_SUCCESS(status)) return nonstd::make_unexpected(std::string(operation) + ": " + std::to_string(uint32_t(status)));
    return {};
}

static uint64_t monotonicUs() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000ULL + static_cast<uint64_t>(now.tv_nsec) / 1000ULL;
}

static NTSTATUS timedGpuWait(uint32_t fence, uint32_t timeoutMs) {
    const uint64_t t0 = monotonicUs();
    const NTSTATUS status = xsdk_gpu_wait(fence, timeoutMs);
    const uint64_t t1 = monotonicUs();
    auto &stats = xbox360GpuStats();
    ++stats.gpuWaits;
    if (t1 >= t0) stats.gpuWaitUs += (t1 - t0);
    return status;
}

namespace {
XsdkShader sharedQuadVertex{};
XsdkShader sharedQuadPixelFull{};
XsdkShader sharedQuadPixelFast{};
unsigned sharedQuadShaderRefs = 0;

// One vertex ring for every image. A batch's slots are reused only after its fence passes.
constexpr uint32_t kQuadFloats = 6 * 6;
constexpr uint32_t kQuadBytes = kQuadFloats * sizeof(float);
constexpr uint32_t kRingSlots = 4096;
constexpr uint32_t kRingBatchSize = 256;
constexpr uint32_t kRingBatches = kRingSlots / kRingBatchSize;
volatile uint32_t *ringVertices = nullptr;
uint32_t ringSlot = 0;
uint32_t ringFences[kRingBatches]{};
bool ringUsed[kRingBatches]{};

// Textures whose owner is gone but which queued draws may still read. Fixed storage, so
// retiring one never allocates, even when memory has run out.
struct RetiredTexture {
    XsdkTexture texture;
    uint32_t fence;
    bool fenced;
};
constexpr size_t kMaxRetired = 128;
constexpr size_t kMaxRetiredBytes = 8 * 1024 * 1024;
RetiredTexture retired[kMaxRetired]{};
size_t retiredCount = 0;
size_t retiredBytes = 0;

void retireTexture(XsdkTexture &texture) {
    if (!texture.texels) return;
    if (retiredCount == kMaxRetired || (retiredCount > 0 && retiredBytes + texture.size_bytes > kMaxRetiredBytes))
        TexturedQuadXbox360::collectRetired(true);
    if (retiredCount == kMaxRetired) {
        Log::logError("Retired texture queue is stuck; retaining a texture until title termination");
    } else {
        retired[retiredCount++] = {texture, 0, false};
        retiredBytes += texture.size_bytes;
    }
    texture = XsdkTexture{};
}

nonstd::expected<void, std::string> acquireQuadShaders() {
    if (sharedQuadShaderRefs == 0) {
        auto result = checked(xsdk_shader_load(&sharedQuadVertex, texture_vertex_shader, sizeof texture_vertex_shader), "vertex shader");
        if (!result) return result;
        result = checked(xsdk_shader_load(&sharedQuadPixelFull, costume_frag.container, costume_frag.container_bytes), "full pixel shader");
        if (!result) {
            xsdk_shader_free(&sharedQuadVertex);
            return result;
        }
        result = checked(xsdk_shader_load(&sharedQuadPixelFast, costume_fast_frag.container, costume_fast_frag.container_bytes), "fast pixel shader");
        if (!result) {
            xsdk_shader_free(&sharedQuadPixelFull);
            xsdk_shader_free(&sharedQuadVertex);
            return result;
        }
        XsdkVertexElement layout[2]{};
        layout[0].usage = XSDK_USAGE_POSITION;
        layout[0].format = XSDK_VERTEX_FLOAT4;
        layout[1].usage = XSDK_USAGE_TEXCOORD;
        layout[1].format = XSDK_VERTEX_FLOAT2;
        layout[1].offset_bytes = 16;
        const uint32_t stride = 24;
        result = checked(xsdk_shader_set_vertex_layout(&sharedQuadVertex, layout, 2, &stride), "vertex layout");
        if (!result) {
            xsdk_shader_free(&sharedQuadPixelFast);
            xsdk_shader_free(&sharedQuadPixelFull);
            xsdk_shader_free(&sharedQuadVertex);
            return result;
        }
        ringVertices = xsdk_gpu_alloc(kQuadBytes * kRingSlots);
        if (!ringVertices) {
            xsdk_shader_free(&sharedQuadPixelFast);
            xsdk_shader_free(&sharedQuadPixelFull);
            xsdk_shader_free(&sharedQuadVertex);
            return nonstd::make_unexpected(std::string("Failed to allocate GPU vertex ring"));
        }
        ringSlot = 0;
        std::fill(std::begin(ringUsed), std::end(ringUsed), false);
    }
    ++sharedQuadShaderRefs;
    return {};
}

void releaseQuadShaders() {
    if (sharedQuadShaderRefs == 0) return;
    --sharedQuadShaderRefs;
    if (sharedQuadShaderRefs == 0) {
        TexturedQuadXbox360::collectRetired(true);
        xbox360GpuStateCache().invalidateShaders();
        if (!NT_SUCCESS(timedGpuWait(xsdk_gpu_fence(), 5000))) {
            Log::logError("Quad GPU wait failed; retaining shared resources until title termination");
            ringVertices = nullptr;
            return;
        }
        xsdk_gpu_free(ringVertices);
        ringVertices = nullptr;
        xsdk_shader_free(&sharedQuadPixelFast);
        xsdk_shader_free(&sharedQuadPixelFull);
        xsdk_shader_free(&sharedQuadVertex);
    }
}
} // namespace

void TexturedQuadXbox360::collectRetired(bool wait) {
    if (retiredCount == 0) return;
    if (!retired[retiredCount - 1].fenced) {
        const uint32_t fence = xsdk_gpu_fence();
        for (size_t i = 0; i < retiredCount; ++i) {
            if (retired[i].fenced) continue;
            retired[i].fence = fence;
            retired[i].fenced = true;
        }
    }
    // Entries stay in retirement order, so the last one carries the newest fence.
    if (wait && !NT_SUCCESS(timedGpuWait(retired[retiredCount - 1].fence, 5000)))
        Log::logError("Retired texture GPU wait failed");
    size_t kept = 0;
    for (size_t i = 0; i < retiredCount; ++i) {
        if (xsdk_gpu_fence_done(retired[i].fence)) {
            retiredBytes -= retired[i].texture.size_bytes;
            xsdk_texture_free(&retired[i].texture);
        } else {
            if (kept != i) retired[kept] = retired[i];
            ++kept;
        }
    }
    retiredCount = kept;
}

nonstd::expected<std::unique_ptr<TexturedQuadXbox360>, std::string> TexturedQuadXbox360::create(const ImageData &image, bool linear) {
    std::unique_ptr<TexturedQuadXbox360> quad(new (std::nothrow) TexturedQuadXbox360());
    if (!quad) return nonstd::make_unexpected(std::string("Out of memory"));
    auto result = quad->init(image, linear);
    if (!result) return nonstd::make_unexpected(result.error());
    return quad;
}

nonstd::expected<void, std::string> TexturedQuadXbox360::init(const ImageData &image, bool linear) {
    texWidth_ = image.width;
    texHeight_ = image.height;
    if (!image.pixels || image.width <= 0 || image.height <= 0 || image.width > XSDK_TEXTURE_MAX_SIZE || image.height > XSDK_TEXTURE_MAX_SIZE || image.format != ImageFormat::RGBA8 || int64_t(image.pitch) < int64_t(image.width) * 4)
        return nonstd::make_unexpected(std::string("Invalid RGBA32 texture data/dimensions/pitch"));
    // On failure the destructor (run when create() drops the object) releases partial state.
    auto fail = [](std::string message) {
        return nonstd::make_unexpected(std::move(message));
    };
    NTSTATUS created = xsdk_texture_create(&texture_, XSDK_FORMAT_R8G8B8A8, image.width, image.height, 1, false);
    if (created == STATUS_NO_MEMORY) {
        collectRetired(true);
        created = xsdk_texture_create(&texture_, XSDK_FORMAT_R8G8B8A8, image.width, image.height, 1, false);
    }
    // Costume loading recognises "Failed to allocate" as memory pressure rather than a broken asset.
    if (created == STATUS_NO_MEMORY) return fail("Failed to allocate GPU texture");
    if (auto r = checked(created, "texture_create"); !r) return fail(r.error());
    // This SDK format explicitly consumes R,G,B,A bytes, not host-native packed words.
    xsdk_texture_upload(&texture_, 0, image.pixels, image.pitch);
    xbox360GpuStateCache().invalidateTexture(&texture_);
    ++xbox360GpuStats().textureUploads;
    if (auto r = acquireQuadShaders(); !r) return fail(r.error());
    shadersAcquired_ = true;
    setSmooth(linear);
    XsdkBlend blend{};
    blend.color_source = XSDK_BLEND_SRC_ALPHA;
    blend.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.alpha_source = XSDK_BLEND_ONE;
    blend.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.color_op = blend.alpha_op = XSDK_BLEND_OP_ADD;
    blend.write_mask = XSDK_WRITE_ALL;
    xsdk_gpu_blend_state(&blend_, &blend);
    XsdkBlend blendOpaque{};
    blendOpaque.color_source = XSDK_BLEND_ONE;
    blendOpaque.color_dest = XSDK_BLEND_ZERO;
    blendOpaque.alpha_source = XSDK_BLEND_ONE;
    blendOpaque.alpha_dest = XSDK_BLEND_ZERO;
    blendOpaque.color_op = blendOpaque.alpha_op = XSDK_BLEND_OP_ADD;
    blendOpaque.write_mask = XSDK_WRITE_ALL;
    xsdk_gpu_blend_state(&blendOpaque_, &blendOpaque);
    XsdkDepthStencil depth{};
    xsdk_gpu_depth_stencil_state(&depth_, &depth);
    XsdkRaster raster{};
    raster.cull = XSDK_CULL_NONE;
    xsdk_gpu_raster_state(&raster_, &raster);
    return {};
}
void TexturedQuadXbox360::render(volatile uint32_t *vertices) {
    auto &stats = xbox360GpuStats();
    auto &cache = xbox360GpuStateCache();
    const bool useFull = xbox360_shader::requiresFullCostumeShader(
        colorEffect_, mosaicEffect_, pixelateEffect_, whirlEffect_, fisheyeEffect_);
    if (useFull) {
        cache.bindShaders(&sharedQuadVertex, &sharedQuadPixelFull);
        cache.uploadLiterals(&costume_frag);
        const float effects[12] = {
            opacity_,
            brightness_,
            colorEffect_,
            mosaicEffect_,
            pixelateEffect_,
            whirlEffect_,
            fisheyeEffect_,
            0.0f,
            static_cast<float>(texWidth_),
            static_cast<float>(texHeight_),
            0.0f,
            0.0f,
        };
        cache.uploadPixelPush(COSTUME_FRAG_PUSH, effects, COSTUME_FRAG_PUSH_REGISTERS);
        ++stats.fullQuadDraws;
    } else {
        cache.bindShaders(&sharedQuadVertex, &sharedQuadPixelFast);
        cache.uploadLiterals(&costume_fast_frag);
        const float fastEffects[4] = {opacity_, brightness_, 0.0f, 0.0f};
        cache.uploadPixelPush(COSTUME_FAST_FRAG_PUSH, fastEffects, COSTUME_FAST_FRAG_PUSH_REGISTERS);
        ++stats.fastQuadDraws;
    }
    cache.bindBlend(blendEnabled_ ? &blend_ : &blendOpaque_);
    cache.bindDepthStencil(&depth_);
    cache.bindRaster(&raster_);
    cache.bindTexture0(&texture_, &sampler_);
    xsdk_gpu_set_vertices(0, xsdk_gpu_address(vertices), kQuadBytes);
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, 6);
    ++stats.drawCalls;
}
TexturedQuadXbox360::~TexturedQuadXbox360() {
    xbox360GpuStateCache().invalidateTexture(&texture_);
    retireTexture(texture_);
    if (shadersAcquired_) releaseQuadShaders();
}

void TexturedQuadXbox360::render(const ImageRenderParams &p, int iw, int ih, int sw, int sh) {
    if (p.subrect) {
        if (iw <= 0 || ih <= 0 || p.subrect->w <= 0 || p.subrect->h <= 0) return;
        const float u0 = static_cast<float>(p.subrect->x) / static_cast<float>(iw);
        const float v0 = static_cast<float>(p.subrect->y) / static_cast<float>(ih);
        const float u1 = static_cast<float>(p.subrect->x + p.subrect->w) / static_cast<float>(iw);
        const float v1 = static_cast<float>(p.subrect->y + p.subrect->h) / static_cast<float>(ih);
        renderRegion(p, p.subrect->w * p.scale * p.stretchX, p.subrect->h * p.scale * p.stretchY, sw, sh, u0, v0, u1, v1);
        return;
    }
    renderRegion(p, iw * p.scale * p.stretchX, ih * p.scale * p.stretchY, sw, sh, 0, 0, 1, 1);
}
void TexturedQuadXbox360::renderRegion(const ImageRenderParams &p, float w, float h, int sw, int sh, float u0, float v0, float u1, float v1) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.scale) || !std::isfinite(p.rotation) || !std::isfinite(w) || !std::isfinite(h))
        return;
    if (p.scale == 0 || w == 0 || h == 0 || p.opacity <= 0) return;
    if (!std::isfinite(p.opacity) || !std::isfinite(p.colorEffect) || !std::isfinite(p.mosaicEffect) ||
        !std::isfinite(p.pixelateEffect) || !std::isfinite(p.whirlEffect) || !std::isfinite(p.fisheyeEffect))
        return;
    blendEnabled_ = p.blend;
    opacity_ = std::clamp(p.opacity, 0.0f, 1.0f);
    brightness_ = std::clamp(p.brightness, -100, 100) / 100.0f;
    colorEffect_ = p.colorEffect;
    mosaicEffect_ = p.mosaicEffect;
    pixelateEffect_ = p.pixelateEffect;
    whirlEffect_ = p.whirlEffect;
    fisheyeEffect_ = p.fisheyeEffect;
    // A draw batch owns its slots until its fence passes. Never overwrite in-flight vertices.
    const uint32_t batch = ringSlot / kRingBatchSize;
    if (ringSlot % kRingBatchSize == 0 && ringUsed[batch] && !xsdk_gpu_fence_done(ringFences[batch]) &&
        !NT_SUCCESS(timedGpuWait(ringFences[batch], 5000))) {
        Log::logError("Image vertex ring fence timed out");
        return;
    }
    volatile uint32_t *const slot = ringVertices + ringSlot * kQuadFloats;
    const float cx = p.centered ? p.x : p.x + w / 2, cy = p.centered ? p.y : p.y + h / 2;
    const float cosine = std::cos(p.rotation), sine = std::sin(p.rotation);
    const int corners[6][2] = {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}};
    float data[6][6];
    for (int i = 0; i < 6; ++i) {
        float x = (corners[i][0] - 0.5f) * w, y = (corners[i][1] - 0.5f) * h;
        float px = cx + x * cosine - y * sine, py = cy + x * sine + y * cosine;
        data[i][0] = 2 * (px - 0.5f) / sw - 1;
        data[i][1] = 1 - 2 * (py - 0.5f) / sh;
        data[i][2] = 0;
        data[i][3] = 1;
        data[i][4] = u0 + (u1 - u0) * (p.flip ? 1 - corners[i][0] : corners[i][0]);
        data[i][5] = v0 + (v1 - v0) * corners[i][1];
    }
    for (unsigned i = 0; i < sizeof data / 4; ++i) {
        uint32_t word;
        memcpy(&word, reinterpret_cast<const uint8_t *>(data) + i * 4, 4);
        slot[i] = word;
    }
    __asm__ volatile("sync" ::: "memory");
    xsdk_gpu_invalidate(xsdk_gpu_address(slot), sizeof data);
    render(slot);
    if (ringSlot % kRingBatchSize == kRingBatchSize - 1) {
        ringFences[batch] = xsdk_gpu_fence();
        ringUsed[batch] = true;
    }
    ringSlot = (ringSlot + 1) % kRingSlots;
}

void TexturedQuadXbox360::setSmooth(bool linear) {
    XsdkSampler sampler{};
    sampler.mag_filter = sampler.min_filter = linear ? XSDK_FILTER_LINEAR : XSDK_FILTER_POINT;
    sampler.mip_filter = XSDK_FILTER_POINT;
    sampler.address_u = sampler.address_v = XSDK_ADDRESS_CLAMP;
    xsdk_texture_sampler_state(&sampler_, &sampler);
}
