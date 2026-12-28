#include "font_atlas.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem.hpp>
#include <log.hpp>
#include <new>

#if defined(__XBOX__) || defined(SE_FONT_ALLOCATION_TEST)
#define SE_FONT_RECOVER_OOM 1
#ifndef STBTT_HAS_RECOVERABLE_ALLOCATION_FAILURE
#error "Font allocation recovery requires the pinned, patched stb input"
#endif
#ifdef __XBOX__
#include <xodk/debug/output.hpp>
#endif
struct FontAllocationState { bool failed = false; };
#ifndef SE_FONT_MALLOC
#define SE_FONT_MALLOC std::malloc
#define SE_FONT_FREE std::free
#endif
static void *fontAllocate(size_t size, void *context) {
    void *p = SE_FONT_MALLOC(size);
    if (!p && size && context) static_cast<FontAllocationState *>(context)->failed = true;
    return p;
}
#define STBTT_malloc(size, context) fontAllocate(size, context)
#define STBTT_free(ptr, context) ((void)(context), SE_FONT_FREE(ptr))
#define STBTT_RECOVER_ALLOCATION_FAILURE 1
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#if defined(__3DS__) || defined(__NDS__) || defined(VITA) || defined(__PSP__) || defined(__WII__) || defined(__GAMECUBE__) || defined(__XBOX__) || defined(__VFLASH__)
static constexpr int exactSizeLimit = 0;
#else
static constexpr int exactSizeLimit = 64;
#endif

#ifdef __VFLASH__
static constexpr int bucketSteps[] = {12, 24, 36, 48, 60, 72, 96, 120, 144, 192, 240};
#else
static constexpr int bucketSteps[] = {12, 16, 20, 24, 32, 40, 50, 64, 80, 100, 128, 160, 200, 256};
#endif
#if defined(__VFLASH__)
static constexpr int maxAtlasDim = 128;
#elif defined(__XBOX__) || defined(__PSP__)
static constexpr int maxAtlasDim = 512;
#else
static constexpr int maxAtlasDim = 2048;
#endif

// V.Flash textures share a small video atlas, so its glyph pages are narrow strips.
static int atlasWidthFor(int dim) {
#ifdef __VFLASH__
    return std::min(dim, 32);
#else
    return dim;
#endif
}

static int initialAtlasDim(int bucket) {
#ifdef __VFLASH__
    return 32;
#else
    return std::min(bucket <= 64 ? 256 : (bucket <= 128 ? 512 : 1024), maxAtlasDim);
#endif
}

static int oversampleFor(int pixelSize) {
#ifdef __VFLASH__
    return 1;
#else
    return (pixelSize <= 24 && pixelSize > exactSizeLimit) ? 2 : 1;
#endif
}

static constexpr unsigned int evictAfterTicks = 5000;

FontGeneration::~FontGeneration() {
    if (packCtx.pixels != nullptr) {
        stbtt_PackEnd(&packCtx);
    }
    if (backendHandle != nullptr && destroyBackendHandle) {
        destroyBackendHandle(backendHandle);
    }
}

FontAtlas::~FontAtlas() = default;

bool FontAtlas::loadFromMemory(std::vector<unsigned char> buffer) {
    fontBuffer = std::move(buffer);
    int offset = stbtt_GetFontOffsetForIndex(fontBuffer.data(), 0);
    if (offset < 0) {
        Log::logError("FontAtlas: no font found in buffer");
        return false;
    }
    if (!stbtt_InitFont(&info, fontBuffer.data(), offset)) {
        Log::logError("FontAtlas: stbtt_InitFont failed");
        return false;
    }
    loaded = true;
    return true;
}

int FontAtlas::pickBucket(float requestedPixelSize, int currentBucket) const {
    if (requestedPixelSize < 1.0f) requestedPixelSize = 1.0f;

    if (requestedPixelSize <= static_cast<float>(exactSizeLimit))
        return std::max(4, static_cast<int>(std::lround(requestedPixelSize)));

    if (currentBucket != 0) {
        float lower = currentBucket * 0.70f;
        float upper = currentBucket * 1.50f;
        if (requestedPixelSize >= lower && requestedPixelSize <= upper) return currentBucket;
    }

    int nearest = bucketSteps[0];
    float bestDiff = std::fabs(requestedPixelSize - (float)bucketSteps[0]);
    for (int step : bucketSteps) {
        float diff = std::fabs(requestedPixelSize - (float)step);
        if (diff < bestDiff) {
            bestDiff = diff;
            nearest = step;
        }
    }
    return nearest;
}

enum class FontPackResult { Complete, NoRoom, NoMemory };

static FontPackResult packFont(FontGeneration &gen, const unsigned char *font,
                               stbtt_pack_range &range) {
#ifndef SE_FONT_RECOVER_OOM
    return stbtt_PackFontRanges(&gen.packCtx, font, 0, &range, 1)
        ? FontPackResult::Complete : FontPackResult::NoRoom;
#else
    // A failed rasterization must not consume packing space or publish partial glyphs.
    // stb is pinned; preserve both its context and node storage, including pointer links.
    auto &ctx = gen.packCtx;
    const auto saved = ctx;
    const auto packing = *static_cast<stbrp_context *>(ctx.pack_info);
    std::array<stbrp_node, maxAtlasDim> nodes;
    const size_t nodeBytes = sizeof(stbrp_node) * (ctx.width - ctx.padding);
    std::memcpy(nodes.data(), ctx.nodes, nodeBytes);
    std::vector<stbrp_rect> rects(range.num_chars), originalRects(range.num_chars);
    FontAllocationState allocation;
    stbtt_fontinfo fontInfo{};
    fontInfo.userdata = &allocation;
    stbtt_InitFont(&fontInfo, font, stbtt_GetFontOffsetForIndex(font, 0));
    ctx.user_allocator_context = &allocation;
    stbtt_PackFontRangesGatherRects(&ctx, &fontInfo, &range, 1, rects.data());
    stbtt_PackFontRangesPackRects(&ctx, rects.data(), range.num_chars);
    bool fits = true;
    for (const auto &r : rects) {
        if (!r.was_packed || r.x < 0 || r.y < 0 || r.x + r.w > ctx.width || r.y + r.h > ctx.height)
            fits = false;
    }
    originalRects = rects; // storage already allocated; no allocation while stb owns the context
    int ok = fits ? stbtt_PackFontRangesRenderIntoRects(&ctx, &fontInfo, &range, 1, rects.data()) : 0;
    ctx.user_allocator_context = saved.user_allocator_context;
    ctx.h_oversample = saved.h_oversample;
    ctx.v_oversample = saved.v_oversample;
    if (ok && !allocation.failed) return FontPackResult::Complete;
    ctx = saved;
    *static_cast<stbrp_context *>(ctx.pack_info) = packing;
    std::memcpy(ctx.nodes, nodes.data(), nodeBytes);
    // Only newly reserved rectangles were touched; existing glyph pixels stay intact.
    if (fits) for (const auto &r : originalRects) {
        if (!r.was_packed || !r.w || !r.h) continue;
        for (int y = r.y; y < r.y + r.h; ++y)
            std::memset(ctx.pixels + y * ctx.stride_in_bytes + r.x, 0, r.w);
    }
    return allocation.failed ? FontPackResult::NoMemory : FontPackResult::NoRoom;
#endif
}

void FontAtlas::reportMemoryFailure() {
    if (memoryWarningReported) return;
    memoryWarningReported = true;
#ifdef __XBOX__
    // The SDK debug sink does not require building a heap-backed std::string.
    xodk::debug::output::Print("<WARN> FontAtlas: out of memory; preserving cached glyphs and deferring new glyphs\n");
#else
    Log::logWarning("FontAtlas: out of memory; preserving cached glyphs and retrying later");
#endif
}

static void deferFontRetry(FontGeneration &gen) {
    gen.retryPending = true;
    gen.retryFrames = 30;
}

bool FontAtlas::growAndRepackAll(FontGeneration &gen) {
    if (gen.atlasHeight >= maxAtlasDim) {
        Log::logWarning("FontAtlas: hit max atlas size, some glyphs may not render");
        return false;
    }
    // Build a replacement before releasing any live CPU atlas or packing context.
    for (int dim = std::min(gen.atlasHeight * 2, maxAtlasDim);; dim = std::min(dim * 2, maxAtlasDim)) {
        FontGeneration next;
        next.pixelSize = gen.pixelSize;
        next.atlasWidth = atlasWidthFor(dim);
        next.atlasHeight = dim;
        next.pixels.assign(size_t(next.atlasWidth) * dim, 0);
        if (!stbtt_PackBegin(&next.packCtx, next.pixels.data(), next.atlasWidth, dim, 0, 1, nullptr)) {
            reportMemoryFailure();
            return false;
        }
        const int oversample = oversampleFor(gen.pixelSize);
        stbtt_PackSetOversampling(&next.packCtx, oversample, oversample);
        std::vector<int> allCodepoints(gen.bakedCodepoints.begin(), gen.bakedCodepoints.end());
        next.packedChars.resize(allCodepoints.size());
        stbtt_pack_range range{};
        range.font_size = float(gen.pixelSize);
        range.array_of_unicode_codepoints = allCodepoints.data();
        range.num_chars = int(allCodepoints.size());
        range.chardata_for_range = next.packedChars.data();
        auto result = packFont(next, fontBuffer.data(), range);
        if (result == FontPackResult::Complete) {
            std::swap(gen.packCtx, next.packCtx);
            gen.pixels.swap(next.pixels);
            gen.packedChars.swap(next.packedChars);
            gen.atlasWidth = next.atlasWidth;
            gen.atlasHeight = dim;
            gen.dirty = true;
            gen.packVersion++;
            return true;
        }
        if (result == FontPackResult::NoMemory) { reportMemoryFailure(); return false; }
        if (dim == maxAtlasDim) return false;
    }
}

void FontAtlas::bakeCodepoints(FontGeneration &gen, const std::vector<uint32_t> &newCodepoints) {
    if (newCodepoints.empty()) return;
    const size_t oldSize = gen.bakedCodepoints.size();
#ifdef SE_FONT_RECOVER_OOM
    try {
#endif
        std::vector<int> toBake;
        toBake.reserve(std::min<size_t>(newCodepoints.size(), 256));
        for (uint32_t cp : newCodepoints) {
            if (gen.codepointIndex.find(cp) != gen.codepointIndex.end()) continue;
            if (std::find(toBake.begin(), toBake.end(), int(cp)) != toBake.end()) continue;
            if (stbtt_FindGlyphIndex(&info, int(cp)) == 0) {
                gen.codepointIndex[cp] = -1;
                continue;
            }
            toBake.push_back(int(cp));
        }
        if (toBake.empty()) { gen.retryPending = false; return; }
        // Allocate the lookup entries first; publishing them after rasterization cannot fail.
        auto nextIndex = gen.codepointIndex;
        for (size_t i = 0; i < toBake.size(); ++i) nextIndex[uint32_t(toBake[i])] = int(oldSize + i);
        gen.bakedCodepoints.reserve(oldSize + toBake.size());
        for (int cp : toBake) gen.bakedCodepoints.push_back(uint32_t(cp));
        gen.packedChars.resize(oldSize + toBake.size());
        stbtt_pack_range range{};
        range.font_size = float(gen.pixelSize);
        range.array_of_unicode_codepoints = toBake.data();
        range.num_chars = int(toBake.size());
        range.chardata_for_range = &gen.packedChars[oldSize];
        auto result = packFont(gen, fontBuffer.data(), range);
        bool ok = result == FontPackResult::Complete;
        if (result == FontPackResult::NoRoom) ok = growAndRepackAll(gen);
        if (!ok) {
            gen.bakedCodepoints.resize(oldSize);
            gen.packedChars.resize(oldSize);
            deferFontRetry(gen);
            if (result == FontPackResult::NoMemory) reportMemoryFailure();
            return;
        }
        gen.codepointIndex.swap(nextIndex);
        gen.retryPending = false;
        memoryWarningReported = false;
        gen.dirty = true;
#ifdef SE_FONT_RECOVER_OOM
    } catch (const std::bad_alloc &) {
        gen.bakedCodepoints.resize(oldSize);
        gen.packedChars.resize(oldSize);
        deferFontRetry(gen);
        reportMemoryFailure();
    }
#endif
}

FontGeneration &FontAtlas::ensureGeneration(int bucket, const std::vector<uint32_t> &codepoints) {
#ifdef SE_FONT_RECOVER_OOM
    try {
        if (unavailableGeneration.pixelSize == bucket && unavailableGeneration.retryPending && unavailableGeneration.retryFrames)
            return unavailableGeneration;
#endif
        auto [it, inserted] = generations.try_emplace(bucket);
        FontGeneration &gen = it->second;
        gen.pixelSize = bucket;
        if (inserted && unavailableGeneration.pixelSize == bucket && unavailableGeneration.retryPending) {
            gen.retryPending = true;
            unavailableGeneration.retryPending = false;
        }
        gen.idleFrames = 0;
        if (gen.retryPending && gen.retryFrames) return gen;
        if (!gen.packCtx.pack_info) {
            float scale = stbtt_ScaleForPixelHeight(&info, float(bucket));
            int ascent, descent, lineGap;
            stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
            gen.ascent = float(ascent) * scale;
            gen.descent = float(descent) * scale;
            gen.lineGap = float(lineGap) * scale;
            FontGeneration next;
            const int dim = initialAtlasDim(bucket);
            const int width = atlasWidthFor(dim);
            next.pixels.assign(size_t(width) * dim, 0);
            if (!stbtt_PackBegin(&next.packCtx, next.pixels.data(), width, dim, 0, 1, nullptr)) {
                deferFontRetry(gen); reportMemoryFailure(); return gen;
            }
            const int oversample = oversampleFor(bucket);
            stbtt_PackSetOversampling(&next.packCtx, oversample, oversample);
            gen.pixels.swap(next.pixels);
            std::swap(gen.packCtx, next.packCtx);
            gen.atlasWidth = width;
            gen.atlasHeight = dim;
        }
        bakeCodepoints(gen, codepoints);
        return gen;
#ifdef SE_FONT_RECOVER_OOM
    } catch (const std::bad_alloc &) {
        reportMemoryFailure();
        auto it = generations.find(bucket);
        FontGeneration &fallback = it == generations.end() ? unavailableGeneration : it->second;
        fallback.pixelSize = bucket;
        deferFontRetry(fallback);
        return fallback;
    }
#endif
}

bool FontAtlas::getGlyphQuad(FontGeneration &gen, uint32_t codepoint, float &penX, float &penY, GlyphQuad &out) const {
    auto it = gen.codepointIndex.find(codepoint);
    if (it == gen.codepointIndex.end() || it->second < 0) {
        float scale = stbtt_ScaleForPixelHeight(&info, (float)gen.pixelSize);
        int advance = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info, (int)codepoint, &advance, &lsb);
        if (advance == 0) advance = (int)(gen.pixelSize * 0.5f / scale);
        penX += (float)advance * scale;
        out = GlyphQuad{};
        return false;
    }

    stbtt_aligned_quad q;
    stbtt_GetPackedQuad(gen.packedChars.data(), gen.atlasWidth, gen.atlasHeight, it->second, &penX, &penY, &q, 1);
    out.x0 = q.x0;
    out.y0 = q.y0;
    out.x1 = q.x1;
    out.y1 = q.y1;
    out.s0 = q.s0;
    out.t0 = q.t0;
    out.s1 = q.s1;
    out.t1 = q.t1;
    out.valid = (q.x1 > q.x0) && (q.y1 > q.y0);
    return true;
}

void FontAtlas::tickEviction() {
    if (unavailableGeneration.retryFrames) --unavailableGeneration.retryFrames;
    for (auto it = generations.begin(); it != generations.end();) {
        if (it->second.retryFrames) --it->second.retryFrames;
        it->second.idleFrames++;
        if (it->second.idleFrames > evictAfterTicks) {
            it = generations.erase(it);
        } else {
            ++it;
        }
    }
}

std::unordered_map<std::string, std::weak_ptr<FontAtlas>> FontManager::cache;

std::shared_ptr<FontAtlas> FontManager::acquire(const std::string &resolvedPath) {
    auto it = cache.find(resolvedPath);
    if (it != cache.end()) {
        if (auto atlas = it->second.lock()) return atlas;
        cache.erase(it);
    }

    auto atlas = std::make_shared<FontAtlas>();
    cache[resolvedPath] = atlas;
    return atlas;
}

void FontManager::tick() {
    for (auto it = cache.begin(); it != cache.end();) {
        if (auto atlas = it->second.lock()) {
            atlas->tickEviction();
            ++it;
        } else {
            it = cache.erase(it);
        }
    }
}

size_t FontManager::memoryBytes() {
    size_t bytes = 0;
    for (const auto &[path, weak] : cache) {
        if (auto atlas = weak.lock()) bytes += atlas->memoryBytes();
    }
    return bytes;
}

size_t FontManager::gpuBytes() {
    size_t bytes = 0;
    for (const auto &[path, weak] : cache) {
        if (auto atlas = weak.lock()) bytes += atlas->gpuBytes();
    }
    return bytes;
}

void FontManager::cleanup() {
    cache.clear();
}
