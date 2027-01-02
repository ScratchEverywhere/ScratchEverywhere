#include "image_xbox.hpp"
#include "nonstd/expected.hpp"
#include "renderer_xbox.hpp"
#include "swizzle.h"
#include "texture_budget.hpp"
#include <log.hpp>
#include <new>
#include "xgu.h"
#include <extension_assets.hpp>
#include <pixel_snap.hpp>
#include <sb2_bitmap_layers.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem.hpp>
#include <image.hpp>
#include <limits>
#include <malloc.h>
#include <memory>
#ifdef SE_NV2A_PROFILE
#include <log.hpp>
#endif
#include <math.hpp>
#include <os.hpp>
#include <runtime.hpp>
#include <stb_image.h>
#include <string>
#include <translation.hpp>
#include <unordered_map>
#include <unordered_set>
#include <unzip.hpp>
#include <utility>
#include <vector>

#ifdef SE_NV2A_PROFILE
#define NV2A_LOG(...) Log::log(__VA_ARGS__)
#else
#define NV2A_LOG(...) ((void)0)
#endif

#include <platforms/xbox/compat.hpp>

static constexpr int TILE_SIZE = 256;
static constexpr int TILE_THRESHOLD = 512;
static inline int getMaxTextureDim() { return OS::isEnhancedPlatform() ? 1024 : 512; }

static void logHeapStatus(const std::string &label) {
#if defined(SE_NV2A_PROFILE) && defined(__XBOX__)
    MM_STATISTICS stats;
    memset(&stats, 0, sizeof(stats));
    stats.Length = sizeof(stats);
    if (NT_SUCCESS(MmQueryStatistics(&stats))) {
        size_t freePages = stats.AvailablePages;
        size_t totalPages = stats.TotalPhysicalPages;
        NV2A_LOG("Physical Memory Stats [" + label + "]: FreePages=" + std::to_string(freePages) +
                 " TotalPages=" + std::to_string(totalPages) +
                 " FreeBytes=" + std::to_string(freePages * 4096));
    }
#else
    (void)label;
#endif
}

#pragma pack(push, 1)
// Native texture cache payload (after Image's .set header):
//   XboxCacheInfo, then the 1-bit alpha mask (maskBytes, none for opaque images), then numTiles times
//   XBTTileHeader + that tile's texture data (DXT blocks or raw 16/32-bit texels).
struct XboxCacheInfo {
    uint32_t isTiled;   // 1: `tiles`, 0: one `texture`
    uint32_t numTiles;  // 1 when not tiled
    uint32_t maskBytes; // ((width + 7) / 8) * height, or 0
};

struct XBTTileHeader {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
    uint32_t dataSize;
    uint32_t codec; // 1 = DXT1, 2 = DXT5, 3 = RGBA32, 4-6 = 16-bit formats
};
#pragma pack(pop)

enum : uint32_t {
    CODEC_DXT1 = 1,
    CODEC_DXT5 = 2,
    CODEC_RGBA32 = 3,
    CODEC_RGB565 = 4,
    CODEC_ARGB1555 = 5,
    CODEC_ARGB4444 = 6
};

static size_t getAvailablePhysicalMemory() {
    MM_STATISTICS stats;
    memset(&stats, 0, sizeof(stats));
    stats.Length = sizeof(stats);
    if (NT_SUCCESS(MmQueryStatistics(&stats))) {
        return static_cast<size_t>(stats.AvailablePages) * 4096;
    }
    return 64 * 1024 * 1024;
}

#define STB_DXT_IMPLEMENTATION
#define STB_DXT_STATIC
#include <stb_dxt.h>

static inline int toPowerOfTwo(int v) {
    if (v <= 1) return 1;
    return 1 << (32 - __builtin_clz(v - 1));
}

static inline void unpackRGB565(uint16_t c, int &r, int &g, int &b) {
    r = (c >> 11) & 31;
    g = (c >> 5) & 63;
    b = c & 31;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
}

static void compressDXT1BlockFast(uint8_t *dst_block, const uint8_t *block, bool isOpaque, bool highQuality) {
    int mode = highQuality ? STB_DXT_HIGHQUAL : STB_DXT_NORMAL;
    if (isOpaque) {
        stb_compress_dxt_block(dst_block, block, 0, mode);
        return;
    }

    uint8_t fixedBlock[64];
    uint16_t opaqueMask = 0;
    int count = 0, sr = 0, sg = 0, sb = 0;
    for (int i = 0; i < 16; i++) {
        if (block[i * 4 + 3] >= 128) {
            opaqueMask |= (1 << i);
            sr += block[i * 4 + 0];
            sg += block[i * 4 + 1];
            sb += block[i * 4 + 2];
            count++;
        }
    }

    if (count == 0) {
        memset(dst_block, 0, 4);
        memset(dst_block + 4, 0xFF, 4);
        return;
    }

    const uint8_t ar = static_cast<uint8_t>(sr / count);
    const uint8_t ag = static_cast<uint8_t>(sg / count);
    const uint8_t ab = static_cast<uint8_t>(sb / count);
    for (int i = 0; i < 16; i++) {
        if (opaqueMask & (1 << i)) {
            memcpy(fixedBlock + i * 4, block + i * 4, 3);
        } else {
            fixedBlock[i * 4 + 0] = ar;
            fixedBlock[i * 4 + 1] = ag;
            fixedBlock[i * 4 + 2] = ab;
        }
        fixedBlock[i * 4 + 3] = 255;
    }

    uint8_t tmp[8];
    stb_compress_dxt_block(tmp, fixedBlock, 0, mode);
    const uint16_t e0 = static_cast<uint16_t>(tmp[0] | (tmp[1] << 8));
    const uint16_t e1 = static_cast<uint16_t>(tmp[2] | (tmp[3] << 8));
    const uint16_t c0 = e0 < e1 ? e0 : e1;
    const uint16_t c1 = e0 < e1 ? e1 : e0;

    int pal[3][3];
    unpackRGB565(c0, pal[0][0], pal[0][1], pal[0][2]);
    unpackRGB565(c1, pal[1][0], pal[1][1], pal[1][2]);
    pal[2][0] = (pal[0][0] + pal[1][0]) / 2;
    pal[2][1] = (pal[0][1] + pal[1][1]) / 2;
    pal[2][2] = (pal[0][2] + pal[1][2]) / 2;

    uint32_t indices = 0;
    for (int i = 0; i < 16; i++) {
        uint32_t idx = 3;
        if (opaqueMask & (1 << i)) {
            int best = 0, bestD = 0x7FFFFFFF;
            for (int k = 0; k < 3; k++) {
                const int dr = block[i * 4 + 0] - pal[k][0];
                const int dg = block[i * 4 + 1] - pal[k][1];
                const int db = block[i * 4 + 2] - pal[k][2];
                const int d = dr * dr + dg * dg + db * db;
                if (d < bestD) {
                    bestD = d;
                    best = k;
                }
            }
            idx = static_cast<uint32_t>(best);
        }
        indices |= idx << (i * 2);
    }

    dst_block[0] = static_cast<uint8_t>(c0 & 0xFF);
    dst_block[1] = static_cast<uint8_t>(c0 >> 8);
    dst_block[2] = static_cast<uint8_t>(c1 & 0xFF);
    dst_block[3] = static_cast<uint8_t>(c1 >> 8);
    dst_block[4] = static_cast<uint8_t>(indices);
    dst_block[5] = static_cast<uint8_t>(indices >> 8);
    dst_block[6] = static_cast<uint8_t>(indices >> 16);
    dst_block[7] = static_cast<uint8_t>(indices >> 24);
}

static inline int dxtBlockBytes(uint32_t codec) { return codec == CODEC_DXT5 ? 16 : 8; }
static inline int dxtPitch(int w, uint32_t codec) { return ((toPowerOfTwo(w) + 3) / 4) * dxtBlockBytes(codec); }
static inline bool isDXTCodec(uint32_t codec) { return codec == CODEC_DXT1 || codec == CODEC_DXT5; }
static inline bool isRawCodec(uint32_t codec) { return codec >= CODEC_RGBA32 && codec <= CODEC_ARGB4444; }
static inline size_t rawCodecBytes(uint32_t codec) { return codec == CODEC_RGBA32 ? 4u : 2u; }

static size_t expectedCacheDataSize(int w, int h, uint32_t codec) {
    if (w <= 0 || h <= 0) return 0;
    const size_t width = static_cast<size_t>(w);
    const size_t height = static_cast<size_t>(h);
    if (isDXTCodec(codec)) {
        const size_t blocksX = (static_cast<size_t>(toPowerOfTwo(w)) + 3) / 4;
        const size_t blocksY = (static_cast<size_t>(toPowerOfTwo(h)) + 3) / 4;
        const size_t blockBytes = static_cast<size_t>(dxtBlockBytes(codec));
        if (blocksX > std::numeric_limits<size_t>::max() / blocksY ||
            blocksX * blocksY > std::numeric_limits<size_t>::max() / blockBytes) return 0;
        return blocksX * blocksY * blockBytes;
    }
    if (isRawCodec(codec)) {
        const size_t bpp = rawCodecBytes(codec);
        if (width > std::numeric_limits<size_t>::max() / height || width * height > std::numeric_limits<size_t>::max() / bpp) return 0;
        return width * height * bpp;
    }
    return 0;
}

static std::vector<uint8_t> encodeRegionDXT(const uint8_t *src, int pitch, int imgW, int imgH,
                                            int tx, int ty, int tw, int th,
                                            uint32_t codec, bool isOpaque, bool highQuality = false) {
    const int blocks_x = (toPowerOfTwo(tw) + 3) / 4;
    const int blocks_y = (toPowerOfTwo(th) + 3) / 4;
    const int bytes = dxtBlockBytes(codec);
    std::vector<uint8_t> out(static_cast<size_t>(blocks_x) * blocks_y * bytes);
    const int max_sx = std::min(tx + tw - 1, imgW - 1);
    const int max_sy = std::min(ty + th - 1, imgH - 1);

    int mode = highQuality ? STB_DXT_HIGHQUAL : STB_DXT_NORMAL;

    uint8_t block[64];
    for (int by = 0; by < blocks_y; by++) {
        for (int bx = 0; bx < blocks_x; bx++) {
            for (int py = 0; py < 4; py++) {
                const int sy = std::min(ty + by * 4 + py, max_sy);
                const uint8_t *row = src + sy * pitch;
                for (int px = 0; px < 4; px++) {
                    const int sx = std::min(tx + bx * 4 + px, max_sx);
                    const uint8_t *pix = row + sx * 4;
                    uint8_t *d = block + (py * 4 + px) * 4;
                    d[0] = pix[0];
                    d[1] = pix[1];
                    d[2] = pix[2];
                    d[3] = (codec == CODEC_DXT5) ? pix[3] : (isOpaque ? 255 : (pix[3] >= 128 ? 255 : 0));
                }
            }
            uint8_t *dst = out.data() + (by * blocks_x + bx) * bytes;
            if (codec == CODEC_DXT5) stb_compress_dxt_block(dst, block, 1, mode);
            else compressDXT1BlockFast(dst, block, isOpaque, highQuality);
        }
    }
    return out;
}

static size_t textureMemoryReserve() {
    return std::max(size_t(2 * 1024 * 1024), xodk::runtime::memory::GetTotalMemoryBytes() / 20);
}

static bool s_buildCompactCache = false; // while precaching: load large images compressed, whatever memory is free

static bool textureModeFits(int w, int h, XboxTextureBudget::Format format, bool tiled, bool cache, bool cachedInput = false) {
    if (s_buildCompactCache && (format == XboxTextureBudget::Format::RGBA32 || format == XboxTextureBudget::Format::Raw16)) return false;
    const auto projection = XboxTextureBudget::project(w, h, format, tiled, cache, cachedInput);
    if (!XboxTextureBudget::fits(projection, getAvailablePhysicalMemory(), textureMemoryReserve())) return false;

    // Uncompressed textures leave part of the memory alone, so that the images after this one still fit when compressed.
    // Asking for the block also covers 128 MB consoles, where textures only get the first 64 MB of what is free.
    const bool compressed = format == XboxTextureBudget::Format::DXT1 || format == XboxTextureBudget::Format::DXT5;
    if (compressed) return Renderer_Xbox::hasTextureMemory(projection.resident);
    return Renderer_Xbox::hasTextureMemory(projection.resident * (OS::isEnhancedPlatform() ? 5 : 8));
}

// Small sprites/pixel art suffer visible block artifacts under 4x4 DXT quantization even when
// global Texture Quality is Low (0); keep small assets eligible for raw formats when RAM allows.
static constexpr size_t SMALL_SPRITE_RAW_PIXELS = 128u * 128u;

static inline bool qualityAllows32Bit(uint8_t quality, size_t area) {
    if (quality >= 2) return true;
    if (quality == 1) return area <= SMALL_SPRITE_RAW_PIXELS || OS::isEnhancedPlatform();
    return area <= 64u * 64u;
}

static inline bool qualityAllows16Bit(uint8_t quality, size_t area) {
    return quality >= 1 || area <= SMALL_SPRITE_RAW_PIXELS;
}

static inline bool qualityPrefers32Bit(uint8_t quality, size_t area) {
    if (quality >= 2) {
        // textureModeFits() still gates actual allocation against available RAM.
        return OS::isEnhancedPlatform() || area <= 512u * 512u;
    }
    if (quality == 1) {
        return area <= SMALL_SPRITE_RAW_PIXELS || OS::isEnhancedPlatform();
    }
    return area <= 64u * 64u;
}

static inline bool qualityPrefers16Bit(uint8_t quality, size_t area, bool isSVGImage, float scale) {
    if (quality >= 2) return true;
    if (quality == 1) return isSVGImage || scale <= 1.0f;
    return area <= SMALL_SPRITE_RAW_PIXELS && (isSVGImage || scale <= 1.0f);
}

static inline bool qualityHighDxt(uint8_t quality, bool isSVGImage, float scale) {
    if (quality == 0) return false;
    return quality >= 2 || scale <= 1.0f || isSVGImage;
}

static void populateAlphaMaskFromRgba(const uint8_t *pixels, int width, int height, int pitch,
                                      bool isOpaque, std::vector<uint8_t> &alphaMask, int &alphaMaskPitch) {
    if (isOpaque || !pixels || width <= 0 || height <= 0) {
        alphaMask.clear();
        alphaMaskPitch = 0;
        return;
    }
    if (!alphaMask.empty() && alphaMaskPitch == (width + 7) / 8) return;

    const size_t maskPitch = (static_cast<size_t>(width) + 7) / 8;
    const size_t maskBytes = maskPitch * static_cast<size_t>(height);
    try {
        std::vector<uint8_t> mask(maskBytes, 0);
        for (int y = 0; y < height; ++y) {
            const uint8_t *row = pixels + static_cast<size_t>(y) * pitch;
            uint8_t *dst = mask.data() + static_cast<size_t>(y) * maskPitch;
            for (int x = 0; x < width; ++x) {
                if (row[x * 4 + 3] != 0) dst[x >> 3] |= static_cast<uint8_t>(1u << (x & 7));
            }
        }
        alphaMask = std::move(mask);
        alphaMaskPitch = static_cast<int>(maskPitch);
    } catch (const std::bad_alloc &) {
        // Leave alphaMask empty if heap is exhausted; discardColorData() / pixels handle fallback.
    }
}

static void reclaimTextureUploadMemory(Renderer_Xbox *r, const Image *keep, bool evictHidden = false);

// Decode only a bounded cache region, never the full original raster.
static std::vector<uint8_t> decodeRawCacheRegion(const uint8_t *source, int sourceWidth,
                                                uint32_t codec, int x0, int y0, int width, int height) {
    const size_t bpp = rawCodecBytes(codec);
    std::vector<uint8_t> rgba(size_t(width) * height * 4);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const uint8_t *pixel = source + (size_t(y0 + y) * sourceWidth + x0 + x) * bpp;
            uint8_t *out = rgba.data() + (size_t(y) * width + x) * 4;
            if (codec == CODEC_RGBA32) {
                std::memcpy(out, pixel, 4);
                continue;
            }
            const unsigned value = unsigned(pixel[0]) | (unsigned(pixel[1]) << 8);
            if (codec == CODEC_RGB565) {
                const unsigned r = (value >> 11) & 31, g = (value >> 5) & 63, b = value & 31;
                out[0] = (r << 3) | (r >> 2);
                out[1] = (g << 2) | (g >> 4);
                out[2] = (b << 3) | (b >> 2);
                out[3] = 255;
            } else if (codec == CODEC_ARGB1555) {
                const unsigned r = (value >> 10) & 31, g = (value >> 5) & 31, b = value & 31;
                out[0] = (r << 3) | (r >> 2);
                out[1] = (g << 3) | (g >> 2);
                out[2] = (b << 3) | (b >> 2);
                out[3] = (value & 0x8000) ? 255 : 0;
            } else {
                out[0] = ((value >> 8) & 15) * 17;
                out[1] = ((value >> 4) & 15) * 17;
                out[2] = (value & 15) * 17;
                out[3] = ((value >> 12) & 15) * 17;
            }
        }
    }
    return rgba;
}

static NV2ATexture *createDXTTexture(Renderer_Xbox *r, int w, int h, uint32_t codec,
                                     const uint8_t *data, const Image *keep = nullptr, int sourcePitch = 0) {
    if (!r || !data || !isDXTCodec(codec) || expectedCacheDataSize(w, h, codec) == 0) return nullptr;
    const uint32_t fmt = (codec == CODEC_DXT5) ? XGU_TEXTURE_FORMAT_DXT5 : XGU_TEXTURE_FORMAT_DXT1;
    NV2ATexture *t = r->createTexture(w, h, fmt, false);
    if (!t) {
        reclaimTextureUploadMemory(r, keep);
        t = r->createTexture(w, h, fmt, false);
    }
    if (!t) return nullptr;

    if (!r->updateTexture(t, data, sourcePitch > 0 ? sourcePitch : dxtPitch(w, codec))) {
        r->destroyTexture(t);
        return nullptr;
    }
    return t;
}

static uint32_t rawCodecFormat(uint32_t codec) {
    switch (codec) {
    case CODEC_RGBA32:
        return XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED;
    case CODEC_RGB565:
        return XGU_TEXTURE_FORMAT_R5G6B5_SWIZZLED;
    case CODEC_ARGB1555:
        return XGU_TEXTURE_FORMAT_A1R5G5B5_SWIZZLED;
    case CODEC_ARGB4444:
        return XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED;
    default:
        return 0;
    }
}

static NV2ATexture *createRawTexture(Renderer_Xbox *r, int w, int h, uint32_t codec,
                                     const uint8_t *data, const Image *keep = nullptr, int sourcePitch = 0) {
    if (!r || !data || !isRawCodec(codec) || expectedCacheDataSize(w, h, codec) == 0) return nullptr;
    const uint32_t fmt = rawCodecFormat(codec);
    NV2ATexture *t = r->createTexture(w, h, fmt, true);
    if (!t) {
        reclaimTextureUploadMemory(r, keep);
        t = r->createTexture(w, h, fmt, true);
    }
    if (!t) return nullptr;
    const int pitch = sourcePitch > 0 ? sourcePitch : w * static_cast<int>(rawCodecBytes(codec));
    if (!r->updateTexture(t, data, pitch)) {
        r->destroyTexture(t);
        return nullptr;
    }
    return t;
}

static std::vector<uint8_t> encodeRegionCache(const uint8_t *src, int pitch, int imgW, int imgH,
                                              int tx, int ty, int tw, int th, uint32_t codec,
                                              bool isOpaque, bool highQuality) {
    if (isDXTCodec(codec)) {
        return encodeRegionDXT(src, pitch, imgW, imgH, tx, ty, tw, th, codec, isOpaque, highQuality);
    }
    std::vector<uint8_t> out(expectedCacheDataSize(tw, th, codec));
    if (out.empty()) return out;
    if (codec == CODEC_RGBA32) {
        for (int y = 0; y < th; ++y) {
            const uint8_t *row = src + static_cast<size_t>(ty + y) * pitch + static_cast<size_t>(tx) * 4;
            memcpy(out.data() + static_cast<size_t>(y) * tw * 4, row, static_cast<size_t>(tw) * 4);
        }
        return out;
    }
    for (int y = 0; y < th; ++y) {
        const uint8_t *row = src + static_cast<size_t>(ty + y) * pitch + static_cast<size_t>(tx) * 4;
        for (int x = 0; x < tw; ++x) {
            const uint8_t r = row[x * 4 + 0];
            const uint8_t g = row[x * 4 + 1];
            const uint8_t b = row[x * 4 + 2];
            const uint8_t a = row[x * 4 + 3];
            uint16_t packed;
            if (codec == CODEC_RGB565) {
                packed = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            } else if (codec == CODEC_ARGB1555) {
                packed = static_cast<uint16_t>(((a >= 128 ? 1 : 0) << 15) | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
            } else {
                packed = static_cast<uint16_t>(((a >> 4) << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4));
            }
            const size_t offset = (static_cast<size_t>(y) * tw + x) * 2;
            memcpy(out.data() + offset, &packed, sizeof(packed));
        }
    }
    return out;
}

void Image_Xbox::destroyTiles() {
    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    for (auto &tile : tiles) {
        if (nv2aRenderer) nv2aRenderer->destroyTexture(tile.texture);
    }
    tiles.clear();
}

nonstd::expected<void, std::string> Image_Xbox::buildTiles() {
    destroyTiles();
    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!nv2aRenderer || !imgData.pixels || imgData.width <= 0 || imgData.height <= 0)
        return nonstd::make_unexpected("No NV2A renderer or source pixels");

    const int maxDim = getMaxTextureDim();
    while (imgData.width > maxDim || imgData.height > maxDim) {
        int dw, dh;
        unsigned char *downscaled = Image::resizeRaster(static_cast<unsigned char *>(imgData.pixels),
                                                        imgData.width, imgData.height, dw, dh, this);
        if (!downscaled) break;
        imgData.scale *= static_cast<float>(dw) / static_cast<float>(imgData.width);
        free(imgData.pixels);
        imgData.pixels = downscaled;
        imgData.width = dw;
        imgData.height = dh;
        imgData.pitch = dw * 4;
    }

    const uint8_t *src = static_cast<const uint8_t *>(imgData.pixels);
    if (!src) return nonstd::make_unexpected("Missing NV2A source pixels");
    const int tileSize = TILE_SIZE;
    const size_t area = static_cast<size_t>(imgData.width) * imgData.height;
    // Budget the complete image, not just one tile, before selecting raw formats,
    // and honor this image's texture quality (0=Low, 1=Medium, 2=High).
    const bool keepEncoded = willWriteCache() && !compactUpload;
    const bool allow32Bit = !compactUpload && qualityAllows32Bit(quality, area) &&
                            textureModeFits(imgData.width, imgData.height, XboxTextureBudget::Format::RGBA32, true, keepEncoded);
    const bool allow16Bit = !compactUpload && qualityAllows16Bit(quality, area) &&
                            textureModeFits(imgData.width, imgData.height, XboxTextureBudget::Format::Raw16, true, keepEncoded);
    const bool prefer32Bit = allow32Bit && qualityPrefers32Bit(quality, area);
    const bool prefer16Bit = allow16Bit && qualityPrefers16Bit(quality, area, isSVGImage, imgData.scale);
    const bool highQualDxt = qualityHighDxt(quality, isSVGImage, imgData.scale);
    std::vector<EncodedTile> encoded;
    const size_t tileCount = size_t((imgData.width + TILE_SIZE - 1) / TILE_SIZE) *
                             ((imgData.height + TILE_SIZE - 1) / TILE_SIZE);
    tiles.reserve(tileCount);
    if (keepEncoded) encoded.reserve(tileCount);

    for (int ty = 0; ty < imgData.height; ty += tileSize) {
        for (int tx = 0; tx < imgData.width; tx += tileSize) {
            Tile tile;
            tile.x = tx;
            tile.y = ty;
            tile.w = std::min(tileSize, imgData.width - tx);
            tile.h = std::min(tileSize, imgData.height - ty);

            bool isOpaqueTile = true;
            bool isBinaryAlpha = true;
            for (int y = 0; y < tile.h; y++) {
                const uint8_t *row = src + static_cast<size_t>(ty + y) * imgData.pitch + tx * 4;
                for (int x = 0; x < tile.w; x++) {
                    const uint8_t a = row[x * 4 + 3];
                    if (a != 255) {
                        isOpaqueTile = false;
                        if (a != 0) isBinaryAlpha = false;
                    }
                }
            }

            const uint32_t codec16 = isOpaqueTile ? CODEC_RGB565 : (isBinaryAlpha ? CODEC_ARGB1555 : CODEC_ARGB4444);
            const uint32_t codecDXT = (isOpaqueTile || isBinaryAlpha) ? CODEC_DXT1 : CODEC_DXT5;
            const uint8_t *tilePixels = src + static_cast<size_t>(ty) * imgData.pitch + tx * 4;
            EncodedTile enc;
            enc.x = tile.x;
            enc.y = tile.y;
            enc.w = tile.w;
            enc.h = tile.h;

            auto upload32 = [&]() {
                NV2ATexture *t = createRawTexture(nv2aRenderer, tile.w, tile.h, CODEC_RGBA32, tilePixels, this, imgData.pitch);
                if (t) {
                    enc.codec = CODEC_RGBA32;
                    enc.rgba = tilePixels;
                    enc.rgbaPitch = imgData.pitch;
                }
                return t;
            };
            auto upload16 = [&]() {
                auto packed = encodeRegionCache(src, imgData.pitch, imgData.width, imgData.height,
                                                tx, ty, tile.w, tile.h, codec16, isOpaqueTile, false);
                if (packed.empty()) return static_cast<NV2ATexture *>(nullptr);
                NV2ATexture *t = createRawTexture(nv2aRenderer, tile.w, tile.h, codec16, packed.data(), this);
                if (t) {
                    enc.codec = codec16;
                    if (keepEncoded) enc.data = std::move(packed);
                }
                return t;
            };
            auto uploadDXT = [&]() {
                auto packed = encodeRegionDXT(src, imgData.pitch, imgData.width, imgData.height,
                                              tx, ty, tile.w, tile.h, codecDXT, isOpaqueTile,
                                              highQualDxt);
                if (packed.empty()) return static_cast<NV2ATexture *>(nullptr);
                NV2ATexture *t = createDXTTexture(nv2aRenderer, tile.w, tile.h, codecDXT, packed.data(), this);
                if (t) {
                    enc.codec = codecDXT;
                    if (keepEncoded) enc.data = std::move(packed);
                }
                return t;
            };

            if (prefer32Bit && textureModeFits(tile.w, tile.h, XboxTextureBudget::Format::RGBA32, false, false)) tile.texture = upload32();
            if (!tile.texture && prefer16Bit && textureModeFits(tile.w, tile.h, XboxTextureBudget::Format::Raw16, false, false)) tile.texture = upload16();
            if (!tile.texture) tile.texture = uploadDXT();
            if (!tile.texture && !prefer16Bit && allow16Bit && textureModeFits(tile.w, tile.h, XboxTextureBudget::Format::Raw16, false, false)) tile.texture = upload16();
            if (!tile.texture && !prefer32Bit && allow32Bit && textureModeFits(tile.w, tile.h, XboxTextureBudget::Format::RGBA32, false, false)) tile.texture = upload32();

            if (!tile.texture) {
                destroyTiles();
                return nonstd::make_unexpected("Failed to allocate texture tile");
            }
            tiles.push_back(tile);
            if (keepEncoded) encoded.push_back(std::move(enc));
        }
    }

    if (keepEncoded) storeInCache(true, encoded);
    encoded.clear();
    encoded.shrink_to_fit();
    if (reloadInfo.valid) {
        populateAlphaMaskFromRgba(src, imgData.width, imgData.height, imgData.pitch, isOpaque, alphaMask, alphaMaskPitch);
        if (isOpaque || !alphaMask.empty()) freePixels();
    }
    return {};
}

void Image_Xbox::renderTiled(ImageRenderParams &params, bool gpuHue) {
#ifndef SE_XBOX_NV2A_HYBRID_HUE
    (void)gpuHue;
#endif
    if (tiles.empty() || !nv2aRenderer) return;

    const float x = params.x;
    const float y = params.y;
    const int brightness = params.brightness;
    const double rotationRad = params.rotation;
    const float scale = params.scale;
    const float opacity = params.opacity;

    if (opacity <= 0.001f) return;
    const uint8_t alpha = static_cast<uint8_t>(opacity * 255);
    if (alpha == 0) return;

    float renderW = (imgData.width / imgData.scale) * scale * params.stretchX;
    float renderH = (imgData.height / imgData.scale) * scale * params.stretchY;
    float renderX = params.centered ? (x - renderW / 2.0f) : x;
    float renderY = params.centered ? (y - renderH / 2.0f) : y;

    const double rotationDeg = Math::radiansToDegrees(rotationRad);
    const bool isCardinalRotation = std::fmod(std::abs(rotationDeg), 90.0) < 0.001 || std::fmod(std::abs(rotationDeg), 90.0) > 89.999;
    if (isCardinalRotation) {
        float snapX, snapY, snapW, snapH;
        PixelSnap::span(renderX, renderW, snapX, snapW);
        PixelSnap::span(renderY, renderH, snapY, snapH, true);
        renderW = std::max(1.0f, std::round(snapX + snapW) - std::round(snapX));
        renderH = std::max(1.0f, std::round(snapY + snapH) - std::round(snapY));
        renderX = std::round(snapX);
        renderY = std::round(snapY);
    }

    float subX = 0.0f, subY = 0.0f;
    float subW = static_cast<float>(imgData.width), subH = static_cast<float>(imgData.height);
    if (params.subrect != nullptr) {
        subX = static_cast<float>(params.subrect->x);
        subY = static_cast<float>(params.subrect->y);
        subW = static_cast<float>(params.subrect->w);
        subH = static_cast<float>(params.subrect->h);
    }
    if (subW <= 0 || subH <= 0) return;

    const float rx = renderW / subW;
    const float ry = renderH / subH;
    const float centerX = renderX + renderW / 2.0f;
    const float centerY = renderY + renderH / 2.0f;

    const float cosA = static_cast<float>(std::cos(rotationRad));
    const float sinA = static_cast<float>(std::sin(rotationRad));

    auto rotatePoint = [&](float px, float py) -> std::pair<float, float> {
        float dx = px - centerX;
        float dy = py - centerY;
        return {centerX + dx * cosA - dy * sinA, centerY + dx * sinA + dy * cosA};
    };

    auto drawPass = [&](uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, NV2ABlendMode blendMode) {
        nv2aRenderer->setBlendMode(blendMode);
        for (const auto &tile : tiles) {
            const float ix0 = std::max(static_cast<float>(tile.x), subX);
            const float iy0 = std::max(static_cast<float>(tile.y), subY);
            const float ix1 = std::min(static_cast<float>(tile.x + tile.w), subX + subW);
            const float iy1 = std::min(static_cast<float>(tile.y + tile.h), subY + subH);
            if (ix1 <= ix0 || iy1 <= iy0) continue;

            float dx0 = (ix0 - subX) * rx;
            float dx1 = (ix1 - subX) * rx;
            float dy0 = (iy0 - subY) * ry;
            float dy1 = (iy1 - subY) * ry;

            if (params.flip) {
                float tmp = renderW - dx1;
                dx1 = renderW - dx0;
                dx0 = tmp;
            }

            float px0 = renderX + dx0, py0 = renderY + dy0;
            float px1 = renderX + dx1, py1 = renderY + dy1;

            if (isCardinalRotation) {
                px0 = std::round(px0);
                py0 = std::round(py0);
                px1 = std::round(px1);
                py1 = std::round(py1);
            }

            auto p_tl = rotatePoint(px0, py0);
            auto p_tr = rotatePoint(px1, py0);
            auto p_br = rotatePoint(px1, py1);
            auto p_bl = rotatePoint(px0, py1);

            if (isCardinalRotation) {
                p_tl.first = std::round(p_tl.first);
                p_tl.second = std::round(p_tl.second);
                p_tr.first = std::round(p_tr.first);
                p_tr.second = std::round(p_tr.second);
                p_br.first = std::round(p_br.first);
                p_br.second = std::round(p_br.second);
                p_bl.first = std::round(p_bl.first);
                p_bl.second = std::round(p_bl.second);
            }

            float u0 = (ix0 - tile.x) / static_cast<float>(tile.w) * tile.texture->uScale;
            float v0 = (iy0 - tile.y) / static_cast<float>(tile.h) * tile.texture->vScale;
            float u1 = (ix1 - tile.x) / static_cast<float>(tile.w) * tile.texture->uScale;
            float v1 = (iy1 - tile.y) / static_cast<float>(tile.h) * tile.texture->vScale;

            if (params.flip) std::swap(u0, u1);

            NV2AVertex quad[6] = {
                {{p_tl.first, p_tl.second}, {cr, cg, cb, ca}, {u0, v0}},
                {{p_tr.first, p_tr.second}, {cr, cg, cb, ca}, {u1, v0}},
                {{p_br.first, p_br.second}, {cr, cg, cb, ca}, {u1, v1}},
                {{p_tl.first, p_tl.second}, {cr, cg, cb, ca}, {u0, v0}},
                {{p_br.first, p_br.second}, {cr, cg, cb, ca}, {u1, v1}},
                {{p_bl.first, p_bl.second}, {cr, cg, cb, ca}, {u0, v1}}};

#ifdef SE_XBOX_NV2A_HYBRID_HUE
            if (gpuHue) {
                nv2aRenderer->drawHueQuad(tile.texture, tile.texture->scaleMode, quad, params.colorEffect);
                continue;
            }
#endif
            nv2aRenderer->bindTexture(tile.texture, tile.texture->scaleMode);
            nv2aRenderer->drawTriangles(quad, 6);
        }
    };

    if (brightness > 0) {
        float b = brightness * 0.01f;
        drawPass(255, 255, 255, alpha, NV2ABlendMode::Blend);
        uint8_t addA = static_cast<uint8_t>(255.0f * b * opacity);
        if (addA > 0) {
            drawPass(255, 255, 255, addA, NV2ABlendMode::Add);
        }
    } else if (brightness < 0) {
        float b = brightness * 0.01f;
        uint8_t dim = static_cast<uint8_t>(255.0f * std::clamp(1.0f + b, 0.0f, 1.0f));
        drawPass(dim, dim, dim, alpha, NV2ABlendMode::Blend);
    } else {
        drawPass(255, 255, 255, alpha, NV2ABlendMode::Blend);
    }
}

static void *extractProjectAsset(const std::string &assetName, size_t &outSize);
static void freeProjectAsset(void *ptr);

static inline void rgb2hsv(float r, float g, float b, float &h, float &s, float &v) {
    float maxC = std::max({r, g, b});
    float minC = std::min({r, g, b});
    float d = maxC - minC;
    v = maxC;
    s = (maxC > 1e-6f) ? (d / maxC) : 0.0f;
    if (d < 1e-6f) {
        h = 0.0f;
    } else if (maxC == r) {
        float seg = (g - b) / d;
        h = (seg < 0.0f ? seg + 6.0f : seg) / 6.0f;
    } else if (maxC == g) {
        h = ((b - r) / d + 2.0f) / 6.0f;
    } else {
        h = ((r - g) / d + 4.0f) / 6.0f;
    }
}

static inline void hsv2rgb(float h, float s, float v, float &r, float &g, float &b) {
    if (s <= 1e-6f) {
        r = g = b = v;
        return;
    }
    h = h - std::floor(h);
    float h6 = h * 6.0f;
    int i = static_cast<int>(h6);
    float f = h6 - static_cast<float>(i);
    float p = v * (1.0f - s);
    float q = v * (1.0f - s * f);
    float t = v * (1.0f - s * (1.0f - f));
    switch (i % 6) {
    case 0:
        r = v;
        g = t;
        b = p;
        break;
    case 1:
        r = q;
        g = v;
        b = p;
        break;
    case 2:
        r = p;
        g = v;
        b = t;
        break;
    case 3:
        r = p;
        g = q;
        b = v;
        break;
    case 4:
        r = t;
        g = p;
        b = v;
        break;
    default:
        r = v;
        g = p;
        b = q;
        break;
    }
}

static void decodeDXT1Block(
    const uint8_t *block,
    uint8_t *dstRGBA,
    int dstPitch,
    int maxW,
    int maxH,
    bool forceFourColor = false) {
    const uint16_t c0 =
        static_cast<uint16_t>(block[0]) |
        (static_cast<uint16_t>(block[1]) << 8);

    const uint16_t c1 =
        static_cast<uint16_t>(block[2]) |
        (static_cast<uint16_t>(block[3]) << 8);

    int r0, g0, b0;
    int r1, g1, b1;

    unpackRGB565(c0, r0, g0, b0);
    unpackRGB565(c1, r1, g1, b1);

    uint8_t palette[4][4] = {
        {static_cast<uint8_t>(r0),
         static_cast<uint8_t>(g0),
         static_cast<uint8_t>(b0),
         255},
        {static_cast<uint8_t>(r1),
         static_cast<uint8_t>(g1),
         static_cast<uint8_t>(b1),
         255},
        {0, 0, 0, 255},
        {0, 0, 0, 255}};

    const bool fourColor = forceFourColor || (c0 > c1);

    if (fourColor) {
        palette[2][0] = static_cast<uint8_t>((2 * r0 + r1) / 3);
        palette[2][1] = static_cast<uint8_t>((2 * g0 + g1) / 3);
        palette[2][2] = static_cast<uint8_t>((2 * b0 + b1) / 3);

        palette[3][0] = static_cast<uint8_t>((r0 + 2 * r1) / 3);
        palette[3][1] = static_cast<uint8_t>((g0 + 2 * g1) / 3);
        palette[3][2] = static_cast<uint8_t>((b0 + 2 * b1) / 3);
    } else {
        palette[2][0] = static_cast<uint8_t>((r0 + r1) / 2);
        palette[2][1] = static_cast<uint8_t>((g0 + g1) / 2);
        palette[2][2] = static_cast<uint8_t>((b0 + b1) / 2);

        palette[3][0] = 0;
        palette[3][1] = 0;
        palette[3][2] = 0;
        palette[3][3] = 0;
    }

    const uint32_t indices =
        static_cast<uint32_t>(block[4]) |
        (static_cast<uint32_t>(block[5]) << 8) |
        (static_cast<uint32_t>(block[6]) << 16) |
        (static_cast<uint32_t>(block[7]) << 24);

    for (int y = 0; y < 4 && y < maxH; ++y) {
        uint8_t *row = dstRGBA + static_cast<size_t>(y) * dstPitch;

        for (int x = 0; x < 4 && x < maxW; ++x) {
            const int shift = (y * 4 + x) * 2;
            const int index = static_cast<int>((indices >> shift) & 3);

            memcpy(row + x * 4, palette[index], 4);
        }
    }
}

static void decodeDXT5Block(
    const uint8_t *block,
    uint8_t *dstRGBA,
    int dstPitch,
    int maxW,
    int maxH) {
    const uint8_t a0 = block[0];
    const uint8_t a1 = block[1];

    uint8_t alphaPalette[8] = {
        a0, a1, 0, 0, 0, 0, 0, 0};

    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) {
            alphaPalette[1 + i] = static_cast<uint8_t>(
                ((7 - i) * a0 + i * a1) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            alphaPalette[1 + i] = static_cast<uint8_t>(
                ((5 - i) * a0 + i * a1) / 5);
        }

        alphaPalette[6] = 0;
        alphaPalette[7] = 255;
    }

    uint64_t alphaIndices = 0;

    for (int i = 0; i < 6; ++i) {
        alphaIndices |=
            static_cast<uint64_t>(block[2 + i]) << (i * 8);
    }

    // DXT5 always uses four-color interpolation for its color block.
    decodeDXT1Block(
        block + 8,
        dstRGBA,
        dstPitch,
        maxW,
        maxH,
        true);

    for (int y = 0; y < 4 && y < maxH; ++y) {
        uint8_t *row = dstRGBA + static_cast<size_t>(y) * dstPitch;

        for (int x = 0; x < 4 && x < maxW; ++x) {
            const int shift = (y * 4 + x) * 3;
            const int alphaIndex =
                static_cast<int>((alphaIndices >> shift) & 7);

            row[x * 4 + 3] = alphaPalette[alphaIndex];
        }
    }
}

static void purgeEffectOwner(Renderer_Xbox *r, const void *owner);

void Image_Xbox::releaseEffects() {
    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    purgeEffectOwner(nv2aRenderer, this);
    for (int i = 0; i < 2; ++i) {
        if (effectSlots[i].texture) {
            if (nv2aRenderer) {
                nv2aRenderer->destroyTexture(effectSlots[i].texture);
            }
            effectSlots[i].texture = nullptr;
        }
        effectSlots[i].color = 0.0f;
        effectSlots[i].fisheye = 0.0f;
        effectSlots[i].whirl = 0.0f;
        effectSlots[i].pixelate = 0.0f;
        effectSlots[i].mosaic = 0.0f;
        effectSlots[i].lastUsedFrame = 0;
    }
    std::vector<uint8_t>().swap(effectSource);
    decltype(hsvCache)().swap(hsvCache);
    hsvW = 0;
    hsvH = 0;
}

static void decodeRawPixel(
    uint32_t codec,
    const uint8_t *src,
    uint8_t *dstRGBA) {
    switch (codec) {
    case CODEC_RGBA32:
        dstRGBA[0] = src[0];
        dstRGBA[1] = src[1];
        dstRGBA[2] = src[2];
        dstRGBA[3] = src[3];
        break;

    case CODEC_RGB565: {
        const uint16_t p =
            static_cast<uint16_t>(src[0]) |
            (static_cast<uint16_t>(src[1]) << 8);

        int r, g, b;
        unpackRGB565(p, r, g, b);

        dstRGBA[0] = static_cast<uint8_t>(r);
        dstRGBA[1] = static_cast<uint8_t>(g);
        dstRGBA[2] = static_cast<uint8_t>(b);
        dstRGBA[3] = 255;
        break;
    }

    case CODEC_ARGB1555: {
        const uint16_t p =
            static_cast<uint16_t>(src[0]) |
            (static_cast<uint16_t>(src[1]) << 8);

        dstRGBA[0] = static_cast<uint8_t>(
            ((p >> 10) & 31) * 255 / 31);
        dstRGBA[1] = static_cast<uint8_t>(
            ((p >> 5) & 31) * 255 / 31);
        dstRGBA[2] = static_cast<uint8_t>(
            (p & 31) * 255 / 31);
        dstRGBA[3] = (p & 0x8000) ? 255 : 0;
        break;
    }

    case CODEC_ARGB4444: {
        const uint16_t p =
            static_cast<uint16_t>(src[0]) |
            (static_cast<uint16_t>(src[1]) << 8);

        dstRGBA[0] = static_cast<uint8_t>(((p >> 8) & 15) * 17);
        dstRGBA[1] = static_cast<uint8_t>(((p >> 4) & 15) * 17);
        dstRGBA[2] = static_cast<uint8_t>((p & 15) * 17);
        dstRGBA[3] = static_cast<uint8_t>(((p >> 12) & 15) * 17);
        break;
    }

    default:
        memset(dstRGBA, 0, 4);
        break;
    }
}

// ---------------------------------------------------------------------------
// Shared, write-once effect-texture cache (color + pixelate)
// ---------------------------------------------------------------------------
// Backing scratch buffer ceiling (256px). The actual per-bake dimension limit is
// chosen dynamically below from Scratch::textureQuality and real-time free RAM.
static constexpr int COLOR_EFFECT_MAX_DIM = 256;
static constexpr int PIXELATE_MAX_DIM = 256;
static constexpr int PIXELATE_MESH_MAX_CELLS = 256;

static int getEffectiveColorMaxDim(size_t freeBytes) {
    if (Scratch::textureQuality >= 2) {
        if (OS::isEnhancedPlatform() || freeBytes >= 10u * 1024u * 1024u) return COLOR_EFFECT_MAX_DIM;
        if (freeBytes >= 5u * 1024u * 1024u) return 192;
        return 128;
    }
    if (Scratch::textureQuality == 1) {
        return freeBytes >= 4u * 1024u * 1024u ? 128 : 64;
    }
    return 64;
}

static int getEffectivePixelateMaxDim(size_t freeBytes) {
    if (Scratch::textureQuality >= 2) {
        if (OS::isEnhancedPlatform() || freeBytes >= 10u * 1024u * 1024u) return PIXELATE_MAX_DIM;
        if (freeBytes >= 5u * 1024u * 1024u) return 192;
        return 128;
    }
    if (Scratch::textureQuality == 1) {
        return freeBytes >= 4u * 1024u * 1024u ? 128 : 64;
    }
    return 64;
}

static inline uint32_t div255(uint32_t x) {
    x += 128;
    return (x + (x >> 8)) >> 8;
}

static inline void rgb2hsvEffect(int r, int g, int b, uint16_t &h, uint8_t &s, uint8_t &v) {
    const int mx = std::max({r, g, b});
    const int mn = std::min({r, g, b});
    const int d = mx - mn;
    int hh = 0;
    int sat = 0;
    if (mx > 0) {
        sat = (d * 255 + mx / 2) / mx;
        if (d > 0) {
            if (mx == r) {
                hh = ((g - b) * 256) / d;
                if (hh < 0) hh += 1536;
            } else if (mx == g) {
                hh = 512 + ((b - r) * 256) / d;
            } else {
                hh = 1024 + ((r - g) * 256) / d;
            }
            if (hh >= 1536) hh -= 1536;
        }
    }
    int val = mx;
    if (val * 1000 < 55 * 255) {
        hh = 0;
        sat = 255;
        val = 14;
    } else if (d * 100 < 9 * mx) {
        hh = 0;
        sat = 23;
    }
    h = static_cast<uint16_t>(hh);
    s = static_cast<uint8_t>(sat);
    v = static_cast<uint8_t>(val);
}

static inline uint32_t hsv2rgbEffect(uint32_t h, uint32_t s, uint32_t v) {
    if (s == 0) return v | (v << 8) | (v << 16);
    const uint32_t seg = h >> 8;
    const uint32_t f = h & 255;
    const uint32_t p = div255(v * (255 - s));
    const uint32_t q = div255(v * (255 - div255(s * f)));
    const uint32_t t = div255(v * (255 - div255(s * (255 - f))));
    uint32_t r, g, b;
    switch (seg) {
    case 0:
        r = v;
        g = t;
        b = p;
        break;
    case 1:
        r = q;
        g = v;
        b = p;
        break;
    case 2:
        r = p;
        g = v;
        b = t;
        break;
    case 3:
        r = p;
        g = q;
        b = v;
        break;
    case 4:
        r = t;
        g = p;
        b = v;
        break;
    default:
        r = v;
        g = p;
        b = q;
        break;
    }
    return r | (g << 8) | (b << 16);
}

static bool computePixelateDims(const ImageRenderParams &params, int srcW, int srcH, float imgScale, int &effW, int &effH) {
    const float texelScale = params.scale / (imgScale > 0.0f ? imgScale : 1.0f);
    const float scaleFactor = std::max(1.0f, texelScale);
    const float amount = (std::abs(params.pixelateEffect) / 10.0f) / scaleFactor;
    if (amount <= 1.0f) return false;

    const int maxDim = getEffectivePixelateMaxDim(getAvailablePhysicalMemory());
    effW = std::min(std::max(2, static_cast<int>(std::round(srcW / amount))), srcW);
    effH = std::min(std::max(2, static_cast<int>(std::round(srcH / amount))), srcH);
    if (effW > maxDim || effH > maxDim) {
        const float g = std::min(static_cast<float>(maxDim) / effW, static_cast<float>(maxDim) / effH);
        effW = std::max(2, static_cast<int>(std::round(effW * g)));
        effH = std::max(2, static_cast<int>(std::round(effH * g)));
    }
    return true;
}

static constexpr int EFFECT_HUE_STEPS = 96;
static constexpr uint16_t EFFECT_NO_HUE = 0xFFFF;
static constexpr uint32_t EFFECT_IDLE_FRAMES = 150;
static constexpr uint32_t EFFECT_SWEEP_INTERVAL = 120;

struct EffectKey {
    const void *owner;
    uint16_t step;
    uint16_t effW;
    uint16_t effH;
    uint8_t isPixelated;
    bool operator==(const EffectKey &o) const {
        return owner == o.owner && step == o.step && effW == o.effW && effH == o.effH &&
               isPixelated == o.isPixelated;
    }
};
struct EffectKeyHash {
    size_t operator()(const EffectKey &k) const {
        uint64_t h = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(k.owner));
        h = h * 0x9E3779B1ull + k.step;
        h = h * 0x9E3779B1ull + k.effW;
        h = h * 0x9E3779B1ull + k.effH;
        h = h * 0x9E3779B1ull + k.isPixelated;
        return static_cast<size_t>(h ^ (h >> 29));
    }
};
struct EffectEntry {
    NV2ATexture *tex;
    uint32_t lastUsed;
};

#ifdef SE_XBOX_NV2A_HYBRID_HUE
struct HuePersistence {
    uint32_t lastFrame;
    uint32_t consecutiveFrames;
    float hue;
};
static constexpr uint32_t HUE_STABLE_FRAMES = 12;
// Bounded shared tracking: clones sharing an image/effect key contribute at
// most one observation per frame. No source-specific class-layout changes.
static std::unordered_map<EffectKey, HuePersistence, EffectKeyHash> s_huePersistence;
static bool observeHueKey(const EffectKey &key, uint32_t frame, float effect) {
    float hue = std::fmod(effect, 200.0f);
    if (hue < 0) hue += 200.0f;
    auto it = s_huePersistence.find(key);
    if (it == s_huePersistence.end()) {
        if (s_huePersistence.size() >= 256) {
            auto oldest = s_huePersistence.begin();
            for (auto entry = s_huePersistence.begin(); entry != s_huePersistence.end(); ++entry)
                if (frame - entry->second.lastFrame > frame - oldest->second.lastFrame) oldest = entry;
            s_huePersistence.erase(oldest);
        }
        it = s_huePersistence.emplace(key, HuePersistence{frame, 1, hue}).first;
    } else if (it->second.hue != hue) {
        // Adjacent animated values can share a quantized CPU cache key.
        // They must not count as an unchanged hue, even within one frame.
        it->second = HuePersistence{frame, 1, hue};
    } else if (it->second.lastFrame != frame) {
        it->second.consecutiveFrames = frame - it->second.lastFrame == 1
                                           ? std::min(HUE_STABLE_FRAMES, it->second.consecutiveFrames + 1)
                                           : 1;
        it->second.lastFrame = frame;
    }
    return it->second.consecutiveFrames >= HUE_STABLE_FRAMES;
}
// One shared budget for all images/clones, using the existing Xbox TSC rate.
// Unknown costs stay GPU. Learn warm bake guards from successful production
// fallback bakes of the same owner/size, rather than importing probe timings.
static constexpr uint64_t HUE_BUDGET_TICKS = 4ull * 733333;
struct HueFrameBudget {
    uint32_t frame = 0;
    bool initialized = false;
    uint64_t spent = 0;
    uint32_t bakes = 0;
    void begin(uint32_t now) {
        if (!initialized || now != frame) {
            frame = now;
            initialized = true;
            spent = 0;
            bakes = 0;
        }
    }
    bool allows(uint64_t estimate) const {
        return estimate && bakes == 0 && spent <= HUE_BUDGET_TICKS &&
               estimate <= HUE_BUDGET_TICKS - spent;
    }
};
static HueFrameBudget s_hueBudget;
static std::unordered_map<EffectKey, uint64_t, EffectKeyHash> s_hueWarmGuards;
static uint32_t s_hueAdmitted = 0, s_hueUnknown = 0, s_hueBudgetDenied = 0;
static uint32_t s_hueOverruns = 0;
static uint64_t s_hueWorstBake = 0;
struct HueBakeMeasurement {
    EffectKey key;
    uint64_t start = __builtin_ia32_rdtsc();
    bool learnWarm, admitted, success = false;
    HueBakeMeasurement(EffectKey k, bool learn, bool admission)
        : key(k), learnWarm(learn), admitted(admission) {}
    ~HueBakeMeasurement() {
        const uint64_t elapsed = __builtin_ia32_rdtsc() - start;
        s_hueBudget.spent += elapsed;
        ++s_hueBudget.bakes;
        s_hueWorstBake = std::max(s_hueWorstBake, elapsed);
        if (admitted && s_hueBudget.spent > HUE_BUDGET_TICKS) ++s_hueOverruns;
        if (success && learnWarm) {
            key.step = 0; // Cost belongs to the owner/size, not one hue.
            if (s_hueWarmGuards.find(key) == s_hueWarmGuards.end() && s_hueWarmGuards.size() >= 256)
                s_hueWarmGuards.erase(s_hueWarmGuards.begin());
            auto &guard = s_hueWarmGuards[key];
            guard = std::max(guard, elapsed + elapsed / 4);
        }
    }
};

#endif

static std::unordered_map<EffectKey, EffectEntry, EffectKeyHash> s_effectCache;
static size_t s_effectCacheBytes = 0;
static size_t s_effectPeakBytes = 0;
static uint32_t s_effectCreated = 0, s_effectEvicted = 0;
static uint32_t s_lastEffectSweep = 0;
static size_t s_effectBudgetOverride = 0;

Image_Xbox::EffectCacheStats Image_Xbox::getEffectCacheStats() {
    return {s_effectCacheBytes, s_effectPeakBytes, s_effectCache.size(), s_effectCreated, s_effectEvicted};
}

size_t Image_Xbox::gpuBytes() const {
    size_t bytes = texture ? texture->allocationSize : 0;
    for (const auto &tile : tiles) {
        if (tile.texture) bytes += tile.texture->allocationSize;
    }
    for (const auto &slot : effectSlots) {
        if (slot.texture) bytes += slot.texture->allocationSize;
    }
    for (const auto &entry : s_effectCache) {
        if (entry.first.owner == this && entry.second.tex) bytes += entry.second.tex->allocationSize;
    }
    return bytes;
}

static size_t effectCacheBudget() {
    if (s_effectBudgetOverride) return s_effectBudgetOverride;
    const size_t freeBytes = getAvailablePhysicalMemory();
    if (OS::isEnhancedPlatform()) {
        return freeBytes >= 24u * 1024u * 1024u ? (12u * 1024u * 1024u) : (6u * 1024u * 1024u);
    }
    if (freeBytes >= 14u * 1024u * 1024u) return 4u * 1024u * 1024u;
    if (freeBytes >= 8u * 1024u * 1024u) return 2u * 1024u * 1024u;
    return 1u * 1024u * 1024u;
}

enum class EffectEvictionReason {
    Idle,
    Budget,
    OwnerReleased,
    AllocationRetry,
    Count
};

static uint32_t s_effectEvictions[static_cast<size_t>(EffectEvictionReason::Count)] = {};

static std::unordered_map<EffectKey, EffectEntry, EffectKeyHash>::iterator
evictEffectEntry(Renderer_Xbox *r, std::unordered_map<EffectKey, EffectEntry, EffectKeyHash>::iterator it, EffectEvictionReason reason) {
    NV2ATexture *t = it->second.tex;
    if (t) {
        s_effectCacheBytes -= std::min(s_effectCacheBytes, t->allocationSize);
        if (r) r->destroyTexture(t);
    }
    ++s_effectEvicted;
    ++s_effectEvictions[static_cast<size_t>(reason)];
    return s_effectCache.erase(it);
}

static bool reclaimEffectCacheMemory(Renderer_Xbox *r, size_t requiredBytes) {
    if (!r) return false;

    const uint32_t currentFrame = Renderer_Xbox::getFrameCounter();

    while (getAvailablePhysicalMemory() < requiredBytes) {
        auto oldest = s_effectCache.end();
        uint32_t oldestAge = 5;

        for (auto it = s_effectCache.begin(); it != s_effectCache.end(); ++it) {
            const uint32_t age = currentFrame - it->second.lastUsed;

            if (age > oldestAge) {
                oldest = it;
                oldestAge = age;
            }
        }

        if (oldest == s_effectCache.end()) {
            break;
        }

        evictEffectEntry(r, oldest, EffectEvictionReason::Budget);
    }

    return getAvailablePhysicalMemory() >= requiredBytes;
}

static void evictAllEffectCacheEntries(Renderer_Xbox *r) {
    for (auto it = s_effectCache.begin(); it != s_effectCache.end();) {
        it = evictEffectEntry(r, it, EffectEvictionReason::AllocationRetry);
    }
}

static void reclaimTextureUploadMemory(Renderer_Xbox *r, const Image *keep, bool evictHidden) {
    // Release deferred GPU storage first; costume enumeration needs CPU heap space.
    evictAllEffectCacheEntries(r);
    if (r) r->reclaimRetiredTextures();
    try {
        Scratch::freeUnusedCostumeImages(keep, evictHidden);
    } catch (const std::bad_alloc &) {
        // Enumeration may still fail. The bounded caller can retry compact storage
        // using whatever the allocation-free reclamation above recovered.
    }
    if (r) r->reclaimRetiredTextures();
    malloc_trim(0);
}

static void trimEffectCache(Renderer_Xbox *r, uint32_t now, const EffectKey *keep) {
    const size_t budget = effectCacheBudget();
    const bool periodic = (now - s_lastEffectSweep) >= EFFECT_SWEEP_INTERVAL;
    if (s_effectCacheBytes <= budget && !periodic) return;
    if (periodic) s_lastEffectSweep = now;

    for (auto it = s_effectCache.begin(); it != s_effectCache.end();) {
        if (now - it->second.lastUsed > EFFECT_IDLE_FRAMES && !(keep && it->first == *keep)) it = evictEffectEntry(r, it, EffectEvictionReason::Idle);
        else ++it;
    }
    if (s_effectCacheBytes <= budget) return;

    // Reclamation must not allocate another container under memory pressure.
    const auto evictOldest = [&](size_t target, bool protectCurrentFrame) {
        while (s_effectCacheBytes > target) {
            auto oldest = s_effectCache.end();
            uint32_t oldestAge = 0;
            for (auto it = s_effectCache.begin(); it != s_effectCache.end(); ++it) {
                if ((keep && it->first == *keep) || (protectCurrentFrame && it->second.lastUsed == now)) continue;
                const uint32_t age = now - it->second.lastUsed;
                if (oldest == s_effectCache.end() || age > oldestAge) {
                    oldest = it;
                    oldestAge = age;
                }
            }
            if (oldest == s_effectCache.end()) break;
            evictEffectEntry(r, oldest, EffectEvictionReason::Budget);
        }
    };
    evictOldest(budget - budget / 8, true);
    evictOldest(budget * 2, false);
}

static void purgeEffectOwner(Renderer_Xbox *r, const void *owner) {
#ifdef SE_XBOX_NV2A_HYBRID_HUE
    for (auto it = s_hueWarmGuards.begin(); it != s_hueWarmGuards.end();) {
        if (it->first.owner == owner) it = s_hueWarmGuards.erase(it);
        else ++it;
    }
    for (auto it = s_huePersistence.begin(); it != s_huePersistence.end();) {
        if (it->first.owner == owner) it = s_huePersistence.erase(it);
        else ++it;
    }
#endif
    for (auto it = s_effectCache.begin(); it != s_effectCache.end();) {
        if (it->first.owner == owner) it = evictEffectEntry(r, it, EffectEvictionReason::OwnerReleased);
        else ++it;
    }
}

#ifdef SE_NV2A_PROFILE
static uint32_t s_fxHits = 0, s_fxBakes = 0, s_fxEvictBytes = 0;
static uint64_t s_fxBakeCycles = 0;
static inline uint64_t fxTsc() { return __builtin_ia32_rdtsc(); }

static std::string formatNumber(double value) {
    const int whole = static_cast<int>(value);
    int milli = static_cast<int>(
        std::abs(value - whole) * 1000.0 + 0.5);

    int adjustedWhole = whole;
    if (milli >= 1000) {
        ++adjustedWhole;
        milli -= 1000;
    }

    std::string fraction = std::to_string(milli);
    while (fraction.size() < 3) {
        fraction = "0" + fraction;
    }

    return std::to_string(adjustedWhole) + "." + fraction;
}

auto formatMs = [](double timeMs) -> std::string {
    int ms = static_cast<int>(timeMs);
    int us = static_cast<int>((timeMs - ms) * 1000.0);
    std::string usStr = std::to_string(std::abs(us));
    if (usStr.length() == 1) usStr = "00" + usStr;
    else if (usStr.length() == 2) usStr = "0" + usStr;
    return std::to_string(ms) + "." + usStr + " ms";
};

static uint32_t s_fxBakeAttempts = 0;
static uint32_t s_fxBakeFailures = 0;

struct EffectBakeProfile {
    uint64_t start;
    bool success = false;

    EffectBakeProfile() : start(fxTsc()) {}

    ~EffectBakeProfile() {
        ++s_fxBakeAttempts;
        s_fxBakeCycles += fxTsc() - start;
        if (success) {
            ++s_fxBakes;
        } else {
            ++s_fxBakeFailures;
        }
    }
};
#endif

const uint8_t *Image_Xbox::getEffectSource(int &outPitch) {
    NV2A_LOG("FX_DEBUG: [A] getEffectSource start - width=" + std::to_string(imgData.width) +
             " height=" + std::to_string(imgData.height) + " hasPixels=" + (imgData.pixels ? "yes" : "no"));
    logHeapStatus("getEffectSource_Start");

    if (imgData.pixels) {
        outPitch = imgData.pitch;
        return static_cast<const uint8_t *>(imgData.pixels);
    }
    if (!effectSource.empty()) {
        outPitch = imgData.width * 4;
        return effectSource.data();
    }

    const size_t rgbaBytes = static_cast<size_t>(imgData.width) * imgData.height * 4;

    // 1. Try reconstructing from the existing non-tiled texture first
    if (texture && texture->data) {
        uint32_t codec = 0;

        if (!texture->isDXT) {
            if (texture->format == XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED)
                codec = CODEC_RGBA32;
            else if (texture->format == XGU_TEXTURE_FORMAT_R5G6B5_SWIZZLED)
                codec = CODEC_RGB565;
            else if (texture->format == XGU_TEXTURE_FORMAT_A1R5G5B5_SWIZZLED)
                codec = CODEC_ARGB1555;
            else if (texture->format == XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED)
                codec = CODEC_ARGB4444;
        }

        if (texture->isDXT || codec != 0) {
            const size_t scratchBytes = (!texture->isDXT && codec != 0) ? texture->allocationSize : 0;
            const size_t totalNeeded = rgbaBytes + scratchBytes + (2 * 1024 * 1024);

            if (getAvailablePhysicalMemory() < totalNeeded) {
                reclaimEffectCacheMemory(nv2aRenderer, totalNeeded);
            }

            const size_t freeBytes = getAvailablePhysicalMemory();
            constexpr size_t reserveBytes = 2 * 1024 * 1024;

            if (rgbaBytes > freeBytes ||
                scratchBytes > freeBytes - rgbaBytes ||
                reserveBytes > freeBytes - rgbaBytes - scratchBytes) {
                NV2A_LOG("FX_DEBUG: Skipping texture reconstruction: insufficient memory required=" +
                         std::to_string(rgbaBytes + scratchBytes) + " free=" + std::to_string(freeBytes));
                return nullptr;
            }

            NV2A_LOG("FX_DEBUG: [C] Reconstructing from non-tiled texture - isDXT=" + std::string(texture->isDXT ? "yes" : "no") +
                     " allocSize=" + std::to_string(texture->allocationSize));
            logHeapStatus("getEffectSource_ReconstructTexture");

            NV2A_LOG("FX_DEBUG: [C1] Before RGBA allocation - bytes=" + std::to_string(rgbaBytes));
            logHeapStatus("BeforeRGBAAllocation");

            effectSource.assign(rgbaBytes, 0);

            NV2A_LOG("FX_DEBUG: [C2] After RGBA allocation");
            logHeapStatus("AfterRGBAAllocation");

            if (texture->isDXT) {
                int blockRows = (imgData.height + 3) / 4;
                int blockCols = (imgData.width + 3) / 4;
                bool isDXT5 = (texture->format == XGU_TEXTURE_FORMAT_DXT5);
                int blockBytes = isDXT5 ? 16 : 8;
                for (int by = 0; by < blockRows; ++by) {
                    for (int bx = 0; bx < blockCols; ++bx) {
                        const uint8_t *block = texture->data + (by * texture->pitch) + (bx * blockBytes);
                        uint8_t *dst = effectSource.data() + (by * 4 * imgData.width * 4) + (bx * 4 * 4);
                        int remW = imgData.width - bx * 4;
                        int remH = imgData.height - by * 4;
                        if (isDXT5) decodeDXT5Block(block, dst, imgData.width * 4, remW, remH);
                        else decodeDXT1Block(block, dst, imgData.width * 4, remW, remH);
                    }
                }
            } else {
                size_t bpp = rawCodecBytes(codec);
                NV2A_LOG("FX_DEBUG: [C3] Before unswizzle allocation - bytes=" + std::to_string(texture->allocationSize));

                std::vector<uint8_t> unswizzled(texture->allocationSize);

                NV2A_LOG("FX_DEBUG: [C4] Before unswizzle_box");
                unswizzle_box(texture->data, texture->texWidth, texture->texHeight, 1, unswizzled.data(), texture->pitch, 0, texture->bytesPerPixel);
                NV2A_LOG("FX_DEBUG: [C5] After unswizzle_box");

                for (int y = 0; y < imgData.height; ++y) {
                    for (int x = 0; x < imgData.width; ++x) {
                        const uint8_t *srcPix = unswizzled.data() + (y * texture->pitch) + (x * bpp);
                        uint8_t *dstPix = effectSource.data() + (y * imgData.width * 4) + (x * 4);
                        decodeRawPixel(codec, srcPix, dstPix);
                    }
                }
            }
        } else {
            NV2A_LOG("FX_DEBUG: Unsupported non-tiled texture format; trying tiles or asset fallback");
        }
    }

    // 2. Try reconstructing from tiled textures next
    if (effectSource.empty() && !tiles.empty()) {
        size_t maxTileScratch = 0;
        for (const auto &tile : tiles) {
            if (tile.texture && !tile.texture->isDXT && tile.texture->allocationSize > maxTileScratch) {
                maxTileScratch = tile.texture->allocationSize;
            }
        }

        const size_t totalNeededTiled = rgbaBytes + maxTileScratch + (2 * 1024 * 1024);
        if (getAvailablePhysicalMemory() < totalNeededTiled) {
            reclaimEffectCacheMemory(nv2aRenderer, totalNeededTiled);
        }

        const size_t freeBytes = getAvailablePhysicalMemory();
        constexpr size_t reserveBytes = 2 * 1024 * 1024;

        if (rgbaBytes > freeBytes ||
            maxTileScratch > freeBytes - rgbaBytes ||
            reserveBytes > freeBytes - rgbaBytes - maxTileScratch) {
            NV2A_LOG("FX_DEBUG: Skipping tiled reconstruction: insufficient memory required=" +
                     std::to_string(rgbaBytes + maxTileScratch) + " free=" + std::to_string(freeBytes));
            return nullptr;
        }

        NV2A_LOG("FX_DEBUG: [C] Reconstructing from tiled textures - tileCount=" + std::to_string(tiles.size()));
        logHeapStatus("getEffectSource_ReconstructTiles");

        NV2A_LOG("FX_DEBUG: [C1] Before RGBA allocation - bytes=" + std::to_string(rgbaBytes));
        logHeapStatus("BeforeRGBAAllocation");

        effectSource.assign(rgbaBytes, 0);

        NV2A_LOG("FX_DEBUG: [C2] After RGBA allocation");
        logHeapStatus("AfterRGBAAllocation");

        bool allTilesDecoded = true;
        for (const auto &tile : tiles) {
            if (!tile.texture || !tile.texture->data) {
                allTilesDecoded = false;
                break;
            }
            if (tile.texture->isDXT) {
                int blockRows = (tile.h + 3) / 4;
                int blockCols = (tile.w + 3) / 4;
                bool isDXT5 = (tile.texture->format == XGU_TEXTURE_FORMAT_DXT5);
                int blockBytes = isDXT5 ? 16 : 8;
                for (int by = 0; by < blockRows; ++by) {
                    for (int bx = 0; bx < blockCols; ++bx) {
                        const uint8_t *block = tile.texture->data + (by * tile.texture->pitch) + (bx * blockBytes);
                        uint8_t *dst = effectSource.data() + ((tile.y + by * 4) * imgData.width * 4) + ((tile.x + bx * 4) * 4);
                        int remW = tile.w - bx * 4;
                        int remH = tile.h - by * 4;
                        if (isDXT5) decodeDXT5Block(block, dst, imgData.width * 4, remW, remH);
                        else decodeDXT1Block(block, dst, imgData.width * 4, remW, remH);
                    }
                }
            } else {
                uint32_t codec = 0;
                if (tile.texture->format == XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED) codec = CODEC_RGBA32;
                else if (tile.texture->format == XGU_TEXTURE_FORMAT_R5G6B5_SWIZZLED) codec = CODEC_RGB565;
                else if (tile.texture->format == XGU_TEXTURE_FORMAT_A1R5G5B5_SWIZZLED) codec = CODEC_ARGB1555;
                else if (tile.texture->format == XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED) codec = CODEC_ARGB4444;

                if (codec != 0) {
                    size_t bpp = rawCodecBytes(codec);
                    std::vector<uint8_t> unswizzled(tile.texture->allocationSize);
                    unswizzle_box(tile.texture->data, tile.texture->texWidth, tile.texture->texHeight, 1, unswizzled.data(), tile.texture->pitch, 0, tile.texture->bytesPerPixel);
                    for (int y = 0; y < tile.h; ++y) {
                        for (int x = 0; x < tile.w; ++x) {
                            const uint8_t *srcPix = unswizzled.data() + (y * tile.texture->pitch) + (x * bpp);
                            uint8_t *dstPix = effectSource.data() + ((tile.y + y) * imgData.width * 4) + ((tile.x + x) * 4);
                            decodeRawPixel(codec, srcPix, dstPix);
                        }
                    }
                } else {
                    allTilesDecoded = false;
                    break;
                }
            }
        }
        if (!allTilesDecoded) {
            std::vector<uint8_t>().swap(effectSource);
        }
    }

    // 3. Only fall back to reloading the original project asset if texture/tile reconstruction is unavailable or failed
    if (effectSource.empty() && !cachedAssetPath.empty()) {
        NV2A_LOG("FX_DEBUG: [B] Falling back to original asset load: " + cachedAssetPath);
        logHeapStatus("getEffectSource_BeforeAssetDecode");

        size_t fileSize = 0;
        void *fileData = extractProjectAsset(cachedAssetPath, fileSize);
        if (fileData && fileSize > 0) {
            int rawW = 0, rawH = 0, channels = 0;
            unsigned char *pix = stbi_load_from_memory(static_cast<const unsigned char *>(fileData), fileSize, &rawW, &rawH, &channels, 4);
            freeProjectAsset(fileData);
            if (!pix || rawW <= 0 || rawH <= 0) {
                logHeapStatus("Image_Decode_OOM_Failure");
                const char *failReason = stbi_failure_reason();
                NV2A_LOG("Physical Memory Stats - Image decode failed: asset=" + cachedAssetPath +
                         " fileSize=" + std::to_string(fileSize) +
                         " stbi_reason=" + (failReason ? failReason : "unknown"));
            }
            if (pix && rawW > 0 && rawH > 0) {
                int curW = rawW, curH = rawH;
                unsigned char *curPixels = pix;
                while (curW > imgData.width * 2 && curH > imgData.height * 2) {
                    int dw, dh;
                    unsigned char *downscaled = Image::resizeRaster(curPixels, curW, curH, dw, dh);
                    if (!downscaled) break;
                    if (curPixels == pix) stbi_image_free(curPixels);
                    else free(curPixels);
                    curPixels = downscaled;
                    curW = dw;
                    curH = dh;
                }
                if (curW == imgData.width && curH == imgData.height) {
                    effectSource.assign(curPixels, curPixels + curW * curH * 4);
                } else {
                    effectSource.resize(static_cast<size_t>(imgData.width) * imgData.height * 4);
                    for (int y = 0; y < imgData.height; ++y) {
                        int sy = (y * curH) / imgData.height;
                        const uint8_t *sRow = curPixels + sy * curW * 4;
                        uint8_t *dRow = effectSource.data() + y * imgData.width * 4;
                        for (int x = 0; x < imgData.width; ++x) {
                            int sx = (x * curW) / imgData.width;
                            memcpy(dRow + x * 4, sRow + sx * 4, 4);
                        }
                    }
                }
                if (curPixels == pix) stbi_image_free(curPixels);
                else free(curPixels);
            }
        }
    }

    if (!effectSource.empty()) {
        outPitch = imgData.width * 4;
        return effectSource.data();
    }
    return nullptr;
}

static uint32_t s_effectLinear[COLOR_EFFECT_MAX_DIM * COLOR_EFFECT_MAX_DIM];
static uint16_t s_effectPacked16[COLOR_EFFECT_MAX_DIM * COLOR_EFFECT_MAX_DIM];

static uint16_t getColorEffectStep(float colorEffect) {
    if (!std::isfinite(colorEffect)) {
        return EFFECT_NO_HUE;
    }

    const float cs = colorEffect / 200.0f;
    const float frac = cs - std::floor(cs);

    const int step = std::clamp(
        static_cast<int>(std::lround(frac * EFFECT_HUE_STEPS)),
        0,
        EFFECT_HUE_STEPS - 1);

    // A step of 0 wraps back to the base hue and requires no separate effect texture.
    return step == 0 ? EFFECT_NO_HUE : static_cast<uint16_t>(step);
}

NV2ATexture *Image_Xbox::acquireEffectTexture(const ImageRenderParams &params, bool residentOnly) {
    if (imgData.width <= 0 || imgData.height <= 0) return nullptr;
    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!nv2aRenderer) return nullptr;

    const int srcW = imgData.width;
    const int srcH = imgData.height;

    const uint16_t step = getColorEffectStep(params.colorEffect);
    const bool hasColor = (step != EFFECT_NO_HUE);
    const uint32_t shift = hasColor ? static_cast<uint32_t>(step) * (1536u / EFFECT_HUE_STEPS) : 0;

    const size_t freeBytesNow = getAvailablePhysicalMemory();
    int effW = 0, effH = 0;
    int pixW = 0, pixH = 0;
    const bool hasPixelGrid = (std::abs(params.pixelateEffect) > 0.001f) &&
                              computePixelateDims(params, srcW, srcH, imgData.scale, pixW, pixH);
    const bool hasMeshEffect = (std::abs(params.whirlEffect) > 0.001f) ||
                               (std::abs(params.fisheyeEffect) > 0.001f) ||
                               (std::abs(params.mosaicEffect) > 0.001f);

    if (hasPixelGrid) {
        effW = pixW;
        effH = pixH;
    } else if (!hasColor && (!hasMeshEffect || texture != nullptr)) {
        return texture;
    } else {
        const float isc = (imgData.scale > 0.0f) ? imgData.scale : 1.0f;
        const float dispMax = std::max((srcW / isc) * params.scale, (srcH / isc) * params.scale);
        int tier = toPowerOfTwo(std::max(1, static_cast<int>(std::ceil(dispMax))));
        tier = std::clamp(tier, 16, getEffectiveColorMaxDim(freeBytesNow));
        const int srcMax = std::max(srcW, srcH);
        if (tier >= srcMax) {
            effW = srcW;
            effH = srcH;
        } else {
            const float f = static_cast<float>(tier) / static_cast<float>(srcMax);
            effW = std::max(1, static_cast<int>(std::lround(srcW * f)));
            effH = std::max(1, static_cast<int>(std::lround(srcH * f)));
        }
    }

#ifdef SE_XBOX_NV2A_HYBRID_HUE
    // Positive brightness still uses CPU hue. Preserve source resolution for
    // bounded ordinary costumes without increasing the global effect budget.
    // Fresh linear allocations are filled directly, without a scratch image.
    bool sourceQuality = false;
    const bool qualityCandidate = !residentOnly && hasColor && params.brightness > 0 &&
                                  !hasPixelGrid && std::abs(params.whirlEffect) <= 0.001f &&
                                  std::abs(params.fisheyeEffect) <= 0.001f && std::abs(params.mosaicEffect) <= 0.001f &&
                                  params.subrect == nullptr && srcW <= 512 && srcH <= 512;
    if (qualityCandidate) {
        const int qualityW = (srcW + 15) & ~15, qualityH = srcH;
        const size_t count = static_cast<size_t>(qualityW) * qualityH;
        const size_t textureBytes = count * 4u;
        const EffectKey fullKey{this, step, static_cast<uint16_t>(srcW), static_cast<uint16_t>(srcH), 0};
        const bool cached = s_effectCache.find(fullKey) != s_effectCache.end();
        if (textureBytes <= effectCacheBudget() / 4 &&
            (cached || freeBytesNow >= 12u * 1024u * 1024u)) {
            effW = srcW;
            effH = srcH;
            sourceQuality = true;
        }
    }
#endif

    const uint32_t currentFrame = Renderer_Xbox::getFrameCounter();
#ifdef SE_NV2A_PROFILE
    {
        static uint32_t s_lastLog = 0;
        if (currentFrame - s_lastLog >= 120) {
            const double frames = static_cast<double>(currentFrame - s_lastLog);
            NV2A_LOG("NV2A fx: hits/f=" + formatNumber(s_fxHits / frames) +
                     " bakes/f=" + formatNumber(s_fxBakes / frames) +
                     " attempts/f=" + formatNumber(s_fxBakeAttempts / frames) +
                     " failures/f=" + formatNumber(s_fxBakeFailures / frames) +
                     " bakeMs/f=" + formatMs(s_fxBakeCycles / 733333.0 / frames) +
                     " cacheKB=" + std::to_string(s_effectCacheBytes / 1024) +
                     " entries=" + std::to_string(s_effectCache.size()));
            s_fxHits = s_fxBakes = s_fxBakeAttempts = s_fxBakeFailures = 0;
            s_fxBakeCycles = 0;
            s_lastLog = currentFrame;
        }
    }
#endif
    effectSlots[0].lastUsedFrame = currentFrame;

    const EffectKey key{this, step, static_cast<uint16_t>(effW), static_cast<uint16_t>(effH), static_cast<uint8_t>(hasPixelGrid ? 1u : 0u)};
#ifdef SE_XBOX_NV2A_HYBRID_HUE
    s_hueBudget.begin(currentFrame);
    const bool fullResolution = effW >= srcW && effH >= srcH;
    bool persistent = false;
    if (residentOnly) {
        persistent = observeHueKey(key, currentFrame, params.colorEffect);
#if defined(SE_XBOX_TRACE_RENDERER) && defined(SE_NV2A_PROFILE)
        static uint32_t resident = 0, suppressed = 0, misses = 0, persistentDraws = 0, qualityGpu = 0, lastReport = 0;
        if (s_effectCache.find(key) != s_effectCache.end()) {
            if (persistent && fullResolution) ++resident;
            else ++suppressed;
        } else ++misses;
        if (persistent) ++persistentDraws;
        if (!fullResolution) ++qualityGpu;
        if (resident + suppressed + misses == 1 || currentFrame - lastReport >= 120) {
            NV2A_LOG("NV2A_HYBRID_POLICY: resident=" + std::to_string(resident) +
                     " misses=" + std::to_string(misses) + " persistentDraws=" + std::to_string(persistentDraws) +
                     " residentSuppressed=" + std::to_string(suppressed) +
                     " qualityGpu=" + std::to_string(qualityGpu) +
                     " stableFrames=" + std::to_string(HUE_STABLE_FRAMES) +
                     " tracked=" + std::to_string(s_huePersistence.size()) + " coldAdmission=budgeted" +
                     " admitted=" + std::to_string(s_hueAdmitted) + " unknown=" + std::to_string(s_hueUnknown) +
                     " budgetDenied=" + std::to_string(s_hueBudgetDenied) + " overruns=" + std::to_string(s_hueOverruns) +
                     " worstBakeUs=" + std::to_string(s_hueWorstBake * 1000 / 733333));
            lastReport = currentFrame;
        }
#endif
    }
    // Gate resident hits and new admissions alike. Even a stable hue must stay
    // GPU if CPU routing would reduce the logical source resolution. Texture
    // allocation padding is deliberately excluded from this comparison.
    if (residentOnly && (!persistent || !fullResolution)) return nullptr;
#endif
    auto found = s_effectCache.find(key);
    if (found != s_effectCache.end()) {
        found->second.lastUsed = currentFrame;
#ifdef SE_NV2A_PROFILE
        ++s_fxHits;
#endif
        return found->second.tex;
    }

#ifdef SE_XBOX_NV2A_HYBRID_HUE
    const bool warmSource = hasColor && !hasPixelGrid && hsvW == effW && hsvH == effH &&
                            hsvCache.size() == static_cast<size_t>(effW) * effH;
    bool hybridAdmission = false;
    if (residentOnly) {
        if (!persistent) return nullptr;
        EffectKey costKey = key;
        costKey.step = 0;
        const auto cost = s_hueWarmGuards.find(costKey);
        if (!warmSource || cost == s_hueWarmGuards.end()) {
            ++s_hueUnknown;
            return nullptr;
        }
        if (!s_hueBudget.allows(cost->second)) {
            ++s_hueBudgetDenied;
            return nullptr;
        }
        hybridAdmission = true;
        ++s_hueAdmitted;
    }
    // Existing unsupported-effect fallback remains mandatory, but its work
    // consumes the same budget and prevents further admission this frame.
    HueBakeMeasurement hueBake(key, warmSource, hybridAdmission);
#else
    if (residentOnly) return nullptr;
#endif

    // Low-memory guard with cache reclamation and rate-limited summary logging
    constexpr size_t kFxMinFreeBytes = 2 * 1024 * 1024;
    if (getAvailablePhysicalMemory() < kFxMinFreeBytes) {
        reclaimEffectCacheMemory(nv2aRenderer, kFxMinFreeBytes);
    }

    if (getAvailablePhysicalMemory() < kFxMinFreeBytes) {
        static uint32_t s_skipCount = 0;
        static uint32_t s_lastSkipLogFrame = 0;
        ++s_skipCount;

        if (currentFrame - s_lastSkipLogFrame >= 120) {
            NV2A_LOG("FX_DEBUG: Low-memory effect skips=" + std::to_string(s_skipCount) +
                     " FreeBytes=" + std::to_string(getAvailablePhysicalMemory()));
            s_skipCount = 0;
            s_lastSkipLogFrame = currentFrame;
        }
        return
#ifdef SE_XBOX_NV2A_HYBRID_HUE
            hybridAdmission ? nullptr :
#endif
                            texture;
    }

#ifdef SE_NV2A_PROFILE
    EffectBakeProfile bakeProfile;
#endif

    const size_t hsvCount = static_cast<size_t>(effW) * effH;
    const bool needSource = !hasColor ||
                            hsvW != effW ||
                            hsvH != effH ||
                            hsvCache.size() != hsvCount;

    int srcPitch = 0;
    const uint8_t *src = nullptr;

    if (needSource) {
        src = getEffectSource(srcPitch);
        if (!src) return
#ifdef SE_XBOX_NV2A_HYBRID_HUE
            hybridAdmission ? nullptr :
#endif
                            texture;
    }

    const bool ownsReconstructedSource = !effectSource.empty() && src == effectSource.data();

    bool linearQuality = false;
#ifdef SE_XBOX_NV2A_HYBRID_HUE
    linearQuality = sourceQuality;
#endif
    const int capW = linearQuality ? ((effW + 15) & ~15) : toPowerOfTwo(effW);
    const int capH = linearQuality ? effH : toPowerOfTwo(effH);
    const bool compactColor = hasColor && !OS::isEnhancedPlatform() &&
                              (quality < 2 || getAvailablePhysicalMemory() < 8u * 1024u * 1024u)
#ifdef SE_XBOX_NV2A_HYBRID_HUE
                              && !sourceQuality
#endif
        ;
    const uint32_t effectFormat = linearQuality ? XGU_TEXTURE_FORMAT_A8R8G8B8 : compactColor ? XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED
                                                                                             : XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED;

    NV2ATexture *tex = nv2aRenderer->createTexture(linearQuality ? effW : capW, linearQuality ? effH : capH, effectFormat, !linearQuality, !linearQuality);

    while (!tex && !s_effectCache.empty()) {
        auto oldest = s_effectCache.end();
        uint32_t oldestAge = 0;
        for (auto it = s_effectCache.begin(); it != s_effectCache.end(); ++it) {
            const uint32_t age = currentFrame - it->second.lastUsed;
            if (oldest == s_effectCache.end() || age > oldestAge) {
                oldest = it;
                oldestAge = age;
            }
        }
        if (oldest == s_effectCache.end()) break;
        evictEffectEntry(nv2aRenderer, oldest, EffectEvictionReason::AllocationRetry);
        tex = nv2aRenderer->createTexture(linearQuality ? effW : capW, linearQuality ? effH : capH, effectFormat, !linearQuality, !linearQuality);
    }

    if (!tex) {
        NV2A_LOG("FX_DEBUG: createTexture ultimately failed; falling back to original texture.");
        if (ownsReconstructedSource) {
            std::vector<uint8_t>().swap(effectSource);
        }
        return
#ifdef SE_XBOX_NV2A_HYBRID_HUE
            hybridAdmission ? nullptr :
#endif
                            texture;
    }

#ifdef SE_XBOX_NV2A_HYBRID_HUE
    int sxArr[512];
#else
    int sxArr[COLOR_EFFECT_MAX_DIM];
#endif
    for (int x = 0; x < effW; ++x) {
        sxArr[x] = std::clamp((x * srcW + (srcW / 2)) / effW, 0, srcW - 1);
    }

    uint32_t *lin = s_effectLinear;
    uint16_t *packed16 = s_effectPacked16;
#ifdef SE_XBOX_NV2A_HYBRID_HUE
    // tex was allocated on this cache miss and has not been submitted to GPU.
    if (linearQuality) lin = reinterpret_cast<uint32_t *>(tex->data);
#endif

    if (hasColor) {
        if (hsvW != effW || hsvH != effH || hsvCache.size() != static_cast<size_t>(effW) * effH) {
            hsvCache.resize(static_cast<size_t>(effW) * effH);
            for (int y = 0; y < effH; ++y) {
                const int sy = std::clamp((y * srcH + (srcH / 2)) / effH, 0, srcH - 1);
                const uint8_t *sRow = src + static_cast<size_t>(sy) * srcPitch;
                EffectHSVA *out = &hsvCache[static_cast<size_t>(y) * effW];
                for (int x = 0; x < effW; ++x) {
                    const uint8_t *p = sRow + sxArr[x] * 4;
                    EffectHSVA &e = out[x];
                    e.a = p[3];
                    if (e.a) {
                        rgb2hsvEffect(p[0], p[1], p[2], e.h, e.s, e.v);
                    } else {
                        e.h = 0;
                        e.s = 0;
                        e.v = 0;
                    }
                }
            }
            hsvW = effW;
            hsvH = effH;
        }

        for (int y = 0; y < effH; ++y) {
            uint32_t *row = lin + static_cast<size_t>(y) * capW;
            const EffectHSVA *hp = &hsvCache[static_cast<size_t>(y) * effW];
            for (int x = 0; x < effW; ++x) {
                const EffectHSVA &e = hp[x];
                if (!e.a) {
                    row[x] = 0;
                } else {
                    uint32_t h2 = e.h + shift;
                    if (h2 >= 1536) h2 -= 1536;
                    uint32_t rgb = hsv2rgbEffect(h2, e.s, e.v);
                    if (linearQuality)
                        rgb = (rgb & 0x0000ff00u) | ((rgb & 0xffu) << 16) | ((rgb >> 16) & 0xffu);
                    row[x] = rgb | (static_cast<uint32_t>(e.a) << 24);
                }
            }
        }
    } else {
        for (int y = 0; y < effH; ++y) {
            const int sy = std::clamp((y * srcH + (srcH / 2)) / effH, 0, srcH - 1);
            const uint8_t *sRow = src + static_cast<size_t>(sy) * srcPitch;
            uint32_t *row = lin + static_cast<size_t>(y) * capW;
            for (int x = 0; x < effW; ++x) {
                memcpy(&row[x], sRow + sxArr[x] * 4, 4);
            }
        }
    }

    if (ownsReconstructedSource) {
        std::vector<uint8_t>().swap(effectSource);
    }

    if (!linearQuality) {
        for (int y = 0; y < effH; ++y) {
            uint32_t *row = lin + static_cast<size_t>(y) * capW;
            for (int x = effW; x < capW; ++x)
                row[x] = row[effW - 1];
        }
        for (int y = effH; y < capH; ++y) {
            memcpy(lin + static_cast<size_t>(y) * capW, lin + static_cast<size_t>(effH - 1) * capW, static_cast<size_t>(capW) * 4);
        }
    }
    if (linearQuality) {
        // Visible pixels were all written above. Initialize every physical
        // padding byte too, without clearing the visible region a second time.
        const size_t rowBytes = static_cast<size_t>(effW) * sizeof(uint32_t);
        for (int y = 0; y < effH; ++y)
            std::memset(tex->data + static_cast<size_t>(y) * tex->pitch + rowBytes,
                        0, static_cast<size_t>(tex->pitch) - rowBytes);
    }

    bool uploadSucceeded = false;

    if (linearQuality) {
        nv2aRenderer->commitTextureUpload(tex);
        uploadSucceeded = true;
    } else if (compactColor) {
        for (int y = 0; y < capH; ++y) {
            const uint8_t *srcRow =
                reinterpret_cast<const uint8_t *>(lin) +
                static_cast<size_t>(y) * capW * 4;

            uint16_t *dstRow = packed16 +
                               static_cast<size_t>(y) * capW;

            for (int x = 0; x < capW; ++x) {
                const uint8_t *p = srcRow + static_cast<size_t>(x) * 4;

                dstRow[x] = static_cast<uint16_t>(
                    ((p[3] >> 4) << 12) |
                    ((p[0] >> 4) << 8) |
                    ((p[1] >> 4) << 4) |
                    (p[2] >> 4));
            }
        }

        uploadSucceeded =
            nv2aRenderer->updateTexture(tex, packed16, capW * 2);
    } else {
        uploadSucceeded =
            nv2aRenderer->updateTexture(tex, lin, capW * 4);
    }

    if (!uploadSucceeded) {
        nv2aRenderer->destroyTexture(tex);
        NV2A_LOG("FX_DEBUG: updateTexture failed; skipping effect bake.");
        return
#ifdef SE_XBOX_NV2A_HYBRID_HUE
            hybridAdmission ? nullptr :
#endif
                            texture;
    }

    // Linear textures use texel coordinates; swizzled textures use normalized UVs.
    tex->uScale = linearQuality ? static_cast<float>(effW) : static_cast<float>(effW) / capW;
    tex->vScale = linearQuality ? static_cast<float>(effH) : static_cast<float>(effH) / capH;

    s_effectCache.emplace(key, EffectEntry{tex, currentFrame});
    s_effectCacheBytes += tex->allocationSize;
    if (s_effectCacheBytes > s_effectPeakBytes) s_effectPeakBytes = s_effectCacheBytes;
    ++s_effectCreated;
    trimEffectCache(nv2aRenderer, currentFrame, &key);

#ifdef SE_NV2A_PROFILE
    bakeProfile.success = true;
#endif
#ifdef SE_XBOX_NV2A_HYBRID_HUE
    hueBake.success = true;
#endif
    return tex;
}

static inline void setNV2AVertexColor(NV2AVertex &v, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    v.color[0] = r;
    v.color[1] = g;
    v.color[2] = b;
    v.color[3] = a;
}

void Image_Xbox::renderMosaic(ImageRenderParams &params, NV2ATexture *activeTex) {
    if (!activeTex || !nv2aRenderer) return;

    const float x = params.x;
    const float y = params.y;
    const int brightness = params.brightness;
    const double rotationRad = params.rotation;
    const float scale = params.scale;
    const float opacity = params.opacity;

    if (opacity <= 0.001f) return;
    const uint8_t alpha = static_cast<uint8_t>(opacity * 255);
    if (alpha == 0) return;

    float renderW = (imgData.width / imgData.scale) * scale;
    float renderH = (imgData.height / imgData.scale) * scale;
    float renderX = params.centered ? (x - renderW / 2.0f) : x;
    float renderY = params.centered ? (y - renderH / 2.0f) : y;

    const double rotationDeg = Math::radiansToDegrees(rotationRad);
    const bool isCardinalRotation = std::fmod(std::abs(rotationDeg), 90.0) < 0.001 || std::fmod(std::abs(rotationDeg), 90.0) > 89.999;
    if (isCardinalRotation) {
        float snapX, snapY, snapW, snapH;
        PixelSnap::span(renderX, renderW, snapX, snapW);
        PixelSnap::span(renderY, renderH, snapY, snapH, true);
        renderW = std::max(1.0f, std::round(snapX + snapW) - std::round(snapX));
        renderH = std::max(1.0f, std::round(snapY + snapH) - std::round(snapY));
        renderX = std::round(snapX);
        renderY = std::round(snapY);
    }

    const float centerX = renderX + renderW / 2.0f;
    const float centerY = renderY + renderH / 2.0f;
    const float cosA = static_cast<float>(std::cos(rotationRad));
    const float sinA = static_cast<float>(std::sin(rotationRad));

    auto rotatePoint = [&](float px, float py) -> std::pair<float, float> {
        float dx = px - centerX;
        float dy = py - centerY;
        return {centerX + dx * cosA - dy * sinA, centerY + dx * sinA + dy * cosA};
    };

    int N = std::clamp(static_cast<int>(std::round((std::abs(params.mosaicEffect) + 10.0f) / 10.0f + 1e-3f)), 1, 16);

    // If texture is a full POT texture without subrect, use GPU texture WRAP (1 quad, 6 verts!)
    bool isFullTexture = (params.subrect == nullptr ||
                          (params.subrect->x == 0 && params.subrect->y == 0 &&
                           params.subrect->w == imgData.width && params.subrect->h == imgData.height));
    if (isFullTexture && activeTex->uScale == 1.0f && activeTex->vScale == 1.0f) {
        auto p_tl = rotatePoint(renderX, renderY);
        auto p_tr = rotatePoint(renderX + renderW, renderY);
        auto p_br = rotatePoint(renderX + renderW, renderY + renderH);
        auto p_bl = rotatePoint(renderX, renderY + renderH);

        if (isCardinalRotation) {
            p_tl.first = std::round(p_tl.first);
            p_tl.second = std::round(p_tl.second);
            p_tr.first = std::round(p_tr.first);
            p_tr.second = std::round(p_tr.second);
            p_br.first = std::round(p_br.first);
            p_br.second = std::round(p_br.second);
            p_bl.first = std::round(p_bl.first);
            p_bl.second = std::round(p_bl.second);
        }

        float u0 = params.flip ? static_cast<float>(N) : 0.0f;
        float u1 = params.flip ? 0.0f : static_cast<float>(N);
        float v0 = 0.0f;
        float v1 = static_cast<float>(N);

        NV2AVertex quadVerts[6] = {
            {{p_tl.first, p_tl.second}, {255, 255, 255, alpha}, {u0, v0}},
            {{p_tr.first, p_tr.second}, {255, 255, 255, alpha}, {u1, v0}},
            {{p_br.first, p_br.second}, {255, 255, 255, alpha}, {u1, v1}},
            {{p_tl.first, p_tl.second}, {255, 255, 255, alpha}, {u0, v0}},
            {{p_br.first, p_br.second}, {255, 255, 255, alpha}, {u1, v1}},
            {{p_bl.first, p_bl.second}, {255, 255, 255, alpha}, {u0, v1}}};

        const NV2AScaleMode mosaicScaleMode = (std::abs(params.pixelateEffect) > 0.001f) ? NV2AScaleMode::Nearest : activeTex->scaleMode;
        nv2aRenderer->bindTexture(activeTex, mosaicScaleMode, /*wrap=*/true);

        if (brightness > 0) {
            float b = brightness * 0.01f;
            nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
            nv2aRenderer->drawTriangles(quadVerts, 6);
            uint8_t addA = static_cast<uint8_t>(255.0f * b * opacity);
            if (addA > 0) {
                for (int i = 0; i < 6; ++i) {
                    setNV2AVertexColor(quadVerts[i], 255, 255, 255, addA);
                }
                nv2aRenderer->setBlendMode(NV2ABlendMode::Add);
                nv2aRenderer->drawTriangles(quadVerts, 6);
            }
        } else if (brightness < 0) {
            float b = brightness * 0.01f;
            uint8_t dim = static_cast<uint8_t>(255.0f * std::clamp(1.0f + b, 0.0f, 1.0f));
            for (int i = 0; i < 6; ++i) {
                setNV2AVertexColor(quadVerts[i], dim, dim, dim, alpha);
            }
            nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
            nv2aRenderer->drawTriangles(quadVerts, 6);
        } else {
            nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
            nv2aRenderer->drawTriangles(quadVerts, 6);
        }
        return;
    }

    // Fallback for subrect or NPOT texture: grid of quads with step vector affine additions
    float subX = 0.0f, subY = 0.0f;
    float subW = static_cast<float>(imgData.width), subH = static_cast<float>(imgData.height);
    if (params.subrect != nullptr) {
        subX = static_cast<float>(params.subrect->x);
        subY = static_cast<float>(params.subrect->y);
        subW = static_cast<float>(params.subrect->w);
        subH = static_cast<float>(params.subrect->h);
    }
    if (subW <= 0 || subH <= 0) return;

    float u0 = (subX / static_cast<float>(imgData.width)) * activeTex->uScale;
    float v0 = (subY / static_cast<float>(imgData.height)) * activeTex->vScale;
    float u1 = ((subX + subW) / static_cast<float>(imgData.width)) * activeTex->uScale;
    float v1 = ((subY + subH) / static_cast<float>(imgData.height)) * activeTex->vScale;

    if (params.flip) {
        std::swap(u0, u1);
    }

    float stepW = renderW / static_cast<float>(N);
    float stepH = renderH / static_cast<float>(N);
    float stepUx = stepW * cosA;
    float stepUy = stepW * sinA;
    float stepVx = -stepH * sinA;
    float stepVy = stepH * cosA;

    auto p00 = rotatePoint(renderX, renderY);

    static NV2AVertex s_mosaicVerts[16 * 16 * 6];
    size_t vertCount = 0;

    uint8_t cr = 255, cg = 255, cb = 255;
    if (brightness < 0) {
        float b = brightness * 0.01f;
        uint8_t dim = static_cast<uint8_t>(255.0f * std::clamp(1.0f + b, 0.0f, 1.0f));
        cr = cg = cb = dim;
    }

    for (int row = 0; row < N; ++row) {
        float rY_x = p00.first + row * stepVx;
        float rY_y = p00.second + row * stepVy;
        float rY1_x = rY_x + stepVx;
        float rY1_y = rY_y + stepVy;

        for (int col = 0; col < N; ++col) {
            float p_tl_x = rY_x + col * stepUx;
            float p_tl_y = rY_y + col * stepUy;
            float p_tr_x = p_tl_x + stepUx;
            float p_tr_y = p_tl_y + stepUy;
            float p_bl_x = rY1_x + col * stepUx;
            float p_bl_y = rY1_y + col * stepUy;
            float p_br_x = p_bl_x + stepUx;
            float p_br_y = p_bl_y + stepUy;

            s_mosaicVerts[vertCount++] = {{p_tl_x, p_tl_y}, {cr, cg, cb, alpha}, {u0, v0}};
            s_mosaicVerts[vertCount++] = {{p_tr_x, p_tr_y}, {cr, cg, cb, alpha}, {u1, v0}};
            s_mosaicVerts[vertCount++] = {{p_br_x, p_br_y}, {cr, cg, cb, alpha}, {u1, v1}};

            s_mosaicVerts[vertCount++] = {{p_tl_x, p_tl_y}, {cr, cg, cb, alpha}, {u0, v0}};
            s_mosaicVerts[vertCount++] = {{p_br_x, p_br_y}, {cr, cg, cb, alpha}, {u1, v1}};
            s_mosaicVerts[vertCount++] = {{p_bl_x, p_bl_y}, {cr, cg, cb, alpha}, {u0, v1}};
        }
    }

    const NV2AScaleMode mosaicScaleMode = (std::abs(params.pixelateEffect) > 0.001f) ? NV2AScaleMode::Nearest : activeTex->scaleMode;
    nv2aRenderer->bindTexture(activeTex, mosaicScaleMode, /*wrap=*/false);
    nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
    nv2aRenderer->drawTriangles(s_mosaicVerts, vertCount);

    if (brightness > 0) {
        float b = brightness * 0.01f;
        uint8_t addA = static_cast<uint8_t>(255.0f * b * opacity);
        if (addA > 0) {
            for (size_t i = 0; i < vertCount; ++i) {
                setNV2AVertexColor(s_mosaicVerts[i], 255, 255, 255, addA);
            }
            nv2aRenderer->setBlendMode(NV2ABlendMode::Add);
            nv2aRenderer->drawTriangles(s_mosaicVerts, vertCount);
        }
    }
}

void Image_Xbox::renderPixelate(ImageRenderParams &params, NV2ATexture *activeTex) {
    if (!activeTex || !nv2aRenderer) return;

    const float x = params.x;
    const float y = params.y;
    const int brightness = params.brightness;
    const double rotationRad = params.rotation;
    const float scale = params.scale;
    const float opacity = params.opacity;

    if (opacity <= 0.001f) return;
    const uint8_t alpha = static_cast<uint8_t>(opacity * 255);
    if (alpha == 0) return;

    float renderW = (imgData.width / imgData.scale) * scale;
    float renderH = (imgData.height / imgData.scale) * scale;
    float renderX = params.centered ? (x - renderW / 2.0f) : x;
    float renderY = params.centered ? (y - renderH / 2.0f) : y;

    const double rotationDeg = Math::radiansToDegrees(rotationRad);
    const bool isCardinalRotation = std::fmod(std::abs(rotationDeg), 90.0) < 0.001 || std::fmod(std::abs(rotationDeg), 90.0) > 89.999;
    if (isCardinalRotation) {
        // snap by edges (not x/w independently) so neighbouring tiles share edges
        float snapX, snapY, snapW, snapH;
        PixelSnap::span(renderX, renderW, snapX, snapW);
        PixelSnap::span(renderY, renderH, snapY, snapH, true);
        renderW = std::max(1.0f, std::round(snapX + snapW) - std::round(snapX));
        renderH = std::max(1.0f, std::round(snapY + snapH) - std::round(snapY));
        renderX = std::round(snapX);
        renderY = std::round(snapY);
    }

    float subX = 0.0f, subY = 0.0f;
    float subW = static_cast<float>(imgData.width), subH = static_cast<float>(imgData.height);
    if (params.subrect != nullptr) {
        subX = static_cast<float>(params.subrect->x);
        subY = static_cast<float>(params.subrect->y);
        subW = static_cast<float>(params.subrect->w);
        subH = static_cast<float>(params.subrect->h);
    }
    if (subW <= 0 || subH <= 0) return;

    float baseU0 = (subX / static_cast<float>(imgData.width)) * activeTex->uScale;
    float baseV0 = (subY / static_cast<float>(imgData.height)) * activeTex->vScale;
    float baseU1 = ((subX + subW) / static_cast<float>(imgData.width)) * activeTex->uScale;
    float baseV1 = ((subY + subH) / static_cast<float>(imgData.height)) * activeTex->vScale;

    if (params.flip) {
        std::swap(baseU0, baseU1);
    }

    const float pixelate = params.pixelateEffect;
    const float absPixelate = std::abs(pixelate);
    const float texelScale = scale / (imgData.scale > 0.0f ? imgData.scale : 1.0f);
    const float scaleFactor = std::max(1.0f, texelScale);
    const float pixelateAmount = absPixelate / 10.0f;
    const float blockSizeTexels = pixelateAmount / scaleFactor;
    const float blockSizeScreen = blockSizeTexels * texelScale;

    const float centerX = renderX + renderW / 2.0f;
    const float centerY = renderY + renderH / 2.0f;
    float cosA = 1.0f;
    float sinA = 0.0f;
    if (rotationRad != 0.0) {
        cosA = static_cast<float>(std::cos(rotationRad));
        sinA = static_cast<float>(std::sin(rotationRad));
    }

    auto rotatePoint = [&](float px, float py) -> std::pair<float, float> {
        if (rotationRad == 0.0) return {px, py};
        float dx = px - centerX;
        float dy = py - centerY;
        return {centerX + dx * cosA - dy * sinA, centerY + dx * sinA + dy * cosA};
    };

    auto drawSingleQuad = [&]() {
        auto p_tl = rotatePoint(renderX, renderY);
        auto p_tr = rotatePoint(renderX + renderW, renderY);
        auto p_br = rotatePoint(renderX + renderW, renderY + renderH);
        auto p_bl = rotatePoint(renderX, renderY + renderH);

        if (isCardinalRotation) {
            p_tl.first = std::round(p_tl.first);
            p_tl.second = std::round(p_tl.second);
            p_tr.first = std::round(p_tr.first);
            p_tr.second = std::round(p_tr.second);
            p_br.first = std::round(p_br.first);
            p_br.second = std::round(p_br.second);
            p_bl.first = std::round(p_bl.first);
            p_bl.second = std::round(p_bl.second);
        }

        uint8_t cr = 255, cg = 255, cb = 255;
        if (brightness < 0) {
            float b = brightness * 0.01f;
            uint8_t dim = static_cast<uint8_t>(255.0f * std::clamp(1.0f + b, 0.0f, 1.0f));
            cr = cg = cb = dim;
        }

        NV2AVertex quadVerts[6] = {
            {{p_tl.first, p_tl.second}, {cr, cg, cb, alpha}, {baseU0, baseV0}},
            {{p_tr.first, p_tr.second}, {cr, cg, cb, alpha}, {baseU1, baseV0}},
            {{p_br.first, p_br.second}, {cr, cg, cb, alpha}, {baseU1, baseV1}},
            {{p_tl.first, p_tl.second}, {cr, cg, cb, alpha}, {baseU0, baseV0}},
            {{p_br.first, p_br.second}, {cr, cg, cb, alpha}, {baseU1, baseV1}},
            {{p_bl.first, p_bl.second}, {cr, cg, cb, alpha}, {baseU0, baseV1}}};

        nv2aRenderer->bindTexture(activeTex, NV2AScaleMode::Nearest, /*wrap=*/false);
        nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
        nv2aRenderer->drawTriangles(quadVerts, 6);

        if (brightness > 0) {
            float b = brightness * 0.01f;
            uint8_t addA = static_cast<uint8_t>(255.0f * b * opacity);
            if (addA > 0) {
                for (int i = 0; i < 6; ++i) {
                    setNV2AVertexColor(quadVerts[i], 255, 255, 255, addA);
                }
                nv2aRenderer->setBlendMode(NV2ABlendMode::Add);
                nv2aRenderer->drawTriangles(quadVerts, 6);
            }
        }
    };

    const bool isFinePixelation = (absPixelate <= 10.0f || blockSizeTexels <= 1.0f || blockSizeScreen <= 1.25f);
    if (isFinePixelation) {
        drawSingleQuad();
        return;
    }

    constexpr int MAX_PIXELATE_GRID = 48;
    int effW = std::max(2, static_cast<int>(std::round(subW / blockSizeTexels)));
    int effH = std::max(2, static_cast<int>(std::round(subH / blockSizeTexels)));

    if (effW >= static_cast<int>(subW) && effH >= static_cast<int>(subH)) {
        drawSingleQuad();
        return;
    }

    if (effW > MAX_PIXELATE_GRID || effH > MAX_PIXELATE_GRID) {
        float gridScale = std::min(static_cast<float>(MAX_PIXELATE_GRID) / effW,
                                   static_cast<float>(MAX_PIXELATE_GRID) / effH);
        effW = std::max(2, static_cast<int>(std::round(effW * gridScale)));
        effH = std::max(2, static_cast<int>(std::round(effH * gridScale)));
    }

    float stepW = renderW / static_cast<float>(effW);
    float stepH = renderH / static_cast<float>(effH);
    float stepUx = stepW * cosA;
    float stepUy = stepW * sinA;
    float stepVx = -stepH * sinA;
    float stepVy = stepH * cosA;

    auto p00 = rotatePoint(renderX, renderY);

    static NV2AVertex s_pixelateVerts[MAX_PIXELATE_GRID * MAX_PIXELATE_GRID * 6];
    size_t vertCount = 0;

    uint8_t cr = 255, cg = 255, cb = 255;
    if (brightness < 0) {
        float b = brightness * 0.01f;
        uint8_t dim = static_cast<uint8_t>(255.0f * std::clamp(1.0f + b, 0.0f, 1.0f));
        cr = cg = cb = dim;
    }

    const float invEffW = 1.0f / static_cast<float>(effW);
    const float invEffH = 1.0f / static_cast<float>(effH);
    const float uSpan = baseU1 - baseU0;
    const float vSpan = baseV1 - baseV0;

    for (int row = 0; row < effH; ++row) {
        float rY_x = p00.first + row * stepVx;
        float rY_y = p00.second + row * stepVy;
        float rY1_x = rY_x + stepVx;
        float rY1_y = rY_y + stepVy;

        float vCenter = baseV0 + (static_cast<float>(row) + 0.5f) * invEffH * vSpan;

        for (int col = 0; col < effW; ++col) {
            float p_tl_x = rY_x + col * stepUx;
            float p_tl_y = rY_y + col * stepUy;
            float p_tr_x = p_tl_x + stepUx;
            float p_tr_y = p_tl_y + stepUy;
            float p_bl_x = rY1_x + col * stepUx;
            float p_bl_y = rY1_y + col * stepUy;
            float p_br_x = p_bl_x + stepUx;
            float p_br_y = p_bl_y + stepUy;

            float uCenter = baseU0 + (static_cast<float>(col) + 0.5f) * invEffW * uSpan;

            s_pixelateVerts[vertCount++] = {{p_tl_x, p_tl_y}, {cr, cg, cb, alpha}, {uCenter, vCenter}};
            s_pixelateVerts[vertCount++] = {{p_tr_x, p_tr_y}, {cr, cg, cb, alpha}, {uCenter, vCenter}};
            s_pixelateVerts[vertCount++] = {{p_br_x, p_br_y}, {cr, cg, cb, alpha}, {uCenter, vCenter}};

            s_pixelateVerts[vertCount++] = {{p_tl_x, p_tl_y}, {cr, cg, cb, alpha}, {uCenter, vCenter}};
            s_pixelateVerts[vertCount++] = {{p_br_x, p_br_y}, {cr, cg, cb, alpha}, {uCenter, vCenter}};
            s_pixelateVerts[vertCount++] = {{p_bl_x, p_bl_y}, {cr, cg, cb, alpha}, {uCenter, vCenter}};
        }
    }

    nv2aRenderer->bindTexture(activeTex, NV2AScaleMode::Nearest, /*wrap=*/false);
    nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
    nv2aRenderer->drawTriangles(s_pixelateVerts, vertCount);

    if (brightness > 0) {
        float b = brightness * 0.01f;
        uint8_t addA = static_cast<uint8_t>(255.0f * b * opacity);
        if (addA > 0) {
            for (size_t i = 0; i < vertCount; ++i) {
                setNV2AVertexColor(s_pixelateVerts[i], 255, 255, 255, addA);
            }
            nv2aRenderer->setBlendMode(NV2ABlendMode::Add);
            nv2aRenderer->drawTriangles(s_pixelateVerts, vertCount);
        }
    }
}

void Image_Xbox::renderDeformedMesh(ImageRenderParams &params, NV2ATexture *activeTex,
                                    bool hasWhirl, bool hasFisheye, bool hasMosaic) {
    if (!activeTex || !nv2aRenderer) return;

    const float x = params.x;
    const float y = params.y;
    const int brightness = params.brightness;
    const double rotationRad = params.rotation;
    const float scale = params.scale;
    const float opacity = params.opacity;

    if (opacity <= 0.001f) return;
    const uint8_t alpha = static_cast<uint8_t>(opacity * 255);
    if (alpha == 0) return;

    float renderW = (imgData.width / imgData.scale) * scale;
    float renderH = (imgData.height / imgData.scale) * scale;
    float renderX = params.centered ? (x - renderW / 2.0f) : x;
    float renderY = params.centered ? (y - renderH / 2.0f) : y;

    const double rotationDeg = Math::radiansToDegrees(rotationRad);
    const bool isCardinalRotation = std::fmod(std::abs(rotationDeg), 90.0) < 0.001 || std::fmod(std::abs(rotationDeg), 90.0) > 89.999;
    if (isCardinalRotation) {
        // snap by edges (not x/w independently) so neighbouring tiles share edges
        float snapX, snapY, snapW, snapH;
        PixelSnap::span(renderX, renderW, snapX, snapW);
        PixelSnap::span(renderY, renderH, snapY, snapH, true);
        renderW = std::max(1.0f, std::round(snapX + snapW) - std::round(snapX));
        renderH = std::max(1.0f, std::round(snapY + snapH) - std::round(snapY));
        renderX = std::round(snapX);
        renderY = std::round(snapY);
    }

    float subX = 0.0f, subY = 0.0f;
    float subW = static_cast<float>(imgData.width), subH = static_cast<float>(imgData.height);
    if (params.subrect != nullptr) {
        subX = static_cast<float>(params.subrect->x);
        subY = static_cast<float>(params.subrect->y);
        subW = static_cast<float>(params.subrect->w);
        subH = static_cast<float>(params.subrect->h);
    }
    if (subW <= 0 || subH <= 0) return;

    float baseU0 = (subX / static_cast<float>(imgData.width)) * activeTex->uScale;
    float baseV0 = (subY / static_cast<float>(imgData.height)) * activeTex->vScale;
    float baseU1 = ((subX + subW) / static_cast<float>(imgData.width)) * activeTex->uScale;
    float baseV1 = ((subY + subH) / static_cast<float>(imgData.height)) * activeTex->vScale;

    if (params.flip) {
        std::swap(baseU0, baseU1);
    }

    const float centerX = renderX + renderW / 2.0f;
    const float centerY = renderY + renderH / 2.0f;
    float cosA = 1.0f;
    float sinA = 0.0f;
    if (rotationRad != 0.0) {
        cosA = static_cast<float>(std::cos(rotationRad));
        sinA = static_cast<float>(std::sin(rotationRad));
    }

    auto rotatePoint = [&](float px, float py) -> std::pair<float, float> {
        if (rotationRad == 0.0) return {px, py};
        float dx = px - centerX;
        float dy = py - centerY;
        return {centerX + dx * cosA - dy * sinA, centerY + dx * sinA + dy * cosA};
    };

    const float mosaic = params.mosaicEffect;
    const float whirl = params.whirlEffect;
    const float fisheye = params.fisheyeEffect;

    const float tiles = hasMosaic ? std::clamp(std::round((std::abs(mosaic) + 10.0f) / 10.0f + 1e-3f), 1.0f, 16.0f) : 1.0f;
    const float whirlRad = whirl * 3.141592653589793f / 180.0f;
    const float fisheyeAmount = std::max(0.0f, (fisheye + 100.0f) / 100.0f);
    const bool doFisheye = hasFisheye && (std::abs(fisheyeAmount - 1.0f) > 0.001f);

    constexpr int M = 8;
    constexpr float invM = 1.0f / static_cast<float>(M);
    struct GridPt {
        std::pair<float, float> pos;
        float u, v;
    };
    GridPt grid[M + 1][M + 1];

    // Cache normalized UV grid for whirl and fisheye to avoid 81 sqrt/sin/cos/pow calls per frame
    static float s_cachedWhirl = -99999.0f;
    static float s_cachedFisheye = -99999.0f;
    static float s_cachedMosaic = -99999.0f;
    static bool s_cachedHasWhirl = false;
    static bool s_cachedDoFisheye = false;
    static bool s_cachedHasMosaic = false;
    static float s_cachedU[M + 1][M + 1];
    static float s_cachedV[M + 1][M + 1];

    if (whirl != s_cachedWhirl || fisheye != s_cachedFisheye || mosaic != s_cachedMosaic ||
        hasWhirl != s_cachedHasWhirl || doFisheye != s_cachedDoFisheye || hasMosaic != s_cachedHasMosaic) {
        for (int j = 0; j <= M; ++j) {
            float gy = static_cast<float>(j) * invM;
            for (int i = 0; i <= M; ++i) {
                float gx = static_cast<float>(i) * invM;
                float u = gx;
                float v = gy;

                if (hasMosaic) {
                    u = u * tiles;
                    u -= std::floor(u);
                    v = v * tiles;
                    v -= std::floor(v);
                }

                float cx = u - 0.5f;
                float cy = v - 0.5f;
                float distSq = cx * cx + cy * cy;

                if (distSq < 0.25f) {
                    if (hasWhirl) {
                        float dist = std::sqrt(distSq);
                        float whirlFactor = 1.0f - (dist * 2.0f);
                        float whirlActual = whirlRad * whirlFactor * whirlFactor;
                        float s = std::sin(whirlActual);
                        float c = std::cos(whirlActual);
                        float ncx = c * cx - s * cy;
                        float ncy = s * cx + c * cy;
                        cx = ncx;
                        cy = ncy;
                    }

                    if (doFisheye) {
                        float vx = cx * 2.0f;
                        float vy = cy * 2.0f;
                        float vecLenSq = vx * vx + vy * vy;
                        if (vecLenSq > 0.000001f) {
                            float vecLen = std::sqrt(vecLenSq);
                            float r = std::pow(std::min(vecLen, 1.0f), fisheyeAmount) * std::max(1.0f, vecLen);
                            float invLen = 1.0f / vecLen;
                            cx = r * (vx * invLen) * 0.5f;
                            cy = r * (vy * invLen) * 0.5f;
                        }
                    }
                }

                s_cachedU[j][i] = std::clamp(cx + 0.5f, 0.0f, 1.0f);
                s_cachedV[j][i] = std::clamp(cy + 0.5f, 0.0f, 1.0f);
            }
        }
        s_cachedWhirl = whirl;
        s_cachedFisheye = fisheye;
        s_cachedMosaic = mosaic;
        s_cachedHasWhirl = hasWhirl;
        s_cachedDoFisheye = doFisheye;
        s_cachedHasMosaic = hasMosaic;
    }

    float stepUx = (renderW * invM) * cosA;
    float stepUy = (renderW * invM) * sinA;
    float stepVx = -(renderH * invM) * sinA;
    float stepVy = (renderH * invM) * cosA;
    auto p00 = rotatePoint(renderX, renderY);

    for (int j = 0; j <= M; ++j) {
        float rY_x = p00.first + j * stepVx;
        float rY_y = p00.second + j * stepVy;

        for (int i = 0; i <= M; ++i) {
            grid[j][i].pos = {rY_x + i * stepUx, rY_y + i * stepUy};
            grid[j][i].u = baseU0 + s_cachedU[j][i] * (baseU1 - baseU0);
            grid[j][i].v = baseV0 + s_cachedV[j][i] * (baseV1 - baseV0);
        }
    }

    static NV2AVertex s_deformedVerts[M * M * 6];
    size_t vertCount = 0;

    uint8_t cr = 255, cg = 255, cb = 255;
    if (brightness < 0) {
        float b = brightness * 0.01f;
        uint8_t dim = static_cast<uint8_t>(255.0f * std::clamp(1.0f + b, 0.0f, 1.0f));
        cr = cg = cb = dim;
    }

    for (int j = 0; j < M; ++j) {
        for (int i = 0; i < M; ++i) {
            const auto &p00_pt = grid[j][i];
            const auto &p10_pt = grid[j][i + 1];
            const auto &p11_pt = grid[j + 1][i + 1];
            const auto &p01_pt = grid[j + 1][i];

            s_deformedVerts[vertCount++] = {{p00_pt.pos.first, p00_pt.pos.second}, {cr, cg, cb, alpha}, {p00_pt.u, p00_pt.v}};
            s_deformedVerts[vertCount++] = {{p10_pt.pos.first, p10_pt.pos.second}, {cr, cg, cb, alpha}, {p10_pt.u, p10_pt.v}};
            s_deformedVerts[vertCount++] = {{p11_pt.pos.first, p11_pt.pos.second}, {cr, cg, cb, alpha}, {p11_pt.u, p11_pt.v}};

            s_deformedVerts[vertCount++] = {{p00_pt.pos.first, p00_pt.pos.second}, {cr, cg, cb, alpha}, {p00_pt.u, p00_pt.v}};
            s_deformedVerts[vertCount++] = {{p11_pt.pos.first, p11_pt.pos.second}, {cr, cg, cb, alpha}, {p11_pt.u, p11_pt.v}};
            s_deformedVerts[vertCount++] = {{p01_pt.pos.first, p01_pt.pos.second}, {cr, cg, cb, alpha}, {p01_pt.u, p01_pt.v}};
        }
    }

    const NV2AScaleMode meshScaleMode = (std::abs(params.pixelateEffect) > 0.001f) ? NV2AScaleMode::Nearest : activeTex->scaleMode;
    nv2aRenderer->bindTexture(activeTex, meshScaleMode, /*wrap=*/false);
    nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
    nv2aRenderer->drawTriangles(s_deformedVerts, vertCount);

    if (brightness > 0) {
        float b = brightness * 0.01f;
        uint8_t addA = static_cast<uint8_t>(255.0f * b * opacity);
        if (addA > 0) {
            for (size_t k = 0; k < vertCount; ++k) {
                setNV2AVertexColor(s_deformedVerts[k], 255, 255, 255, addA);
            }
            nv2aRenderer->setBlendMode(NV2ABlendMode::Add);
            nv2aRenderer->drawTriangles(s_deformedVerts, vertCount);
        }
    }
}

void Image_Xbox::render(ImageRenderParams &params) {
    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!nv2aRenderer) return;

    const uint16_t colorStep = getColorEffectStep(params.colorEffect);
    const bool hasColor = (colorStep != EFFECT_NO_HUE);

    const bool hasWhirl = (std::abs(params.whirlEffect) > 0.001f);
    const bool hasFisheye = (std::abs(params.fisheyeEffect) > 0.001f);
    const bool hasMosaic = (std::abs(params.mosaicEffect) > 0.001f);
    const bool hasPixelate = (std::abs(params.pixelateEffect) > 0.001f);
    const bool hasEffects = (hasWhirl || hasFisheye || hasMosaic || hasPixelate || hasColor);

#ifdef SE_XBOX_NV2A_HYBRID_HUE
    // Eligibility is independent of the future cache-admission policy. Combined
    // Positive brightness and geometric effects retain the CPU path. Dimming
    // uses the existing vertex RGB modulation after the hue transformation.
    bool gpuHue = hasColor && std::isfinite(params.colorEffect) &&
                  params.brightness <= 0 && !hasWhirl && !hasFisheye && !hasMosaic && !hasPixelate &&
                  params.subrect == nullptr;
    NV2ATexture *residentHueTexture = nullptr;
    const NV2ATexture *rejectedHueTexture = nullptr;
    bool hueTextureRejected = false;
    if (gpuHue) {
        if (!tiles.empty()) {
            for (const auto &tile : tiles) {
                if (!Renderer_Xbox::supportsHueTexture(tile.texture)) {
                    rejectedHueTexture = tile.texture;
                    hueTextureRejected = true;
                    gpuHue = false;
                    break;
                }
            }
        } else {
            gpuHue = Renderer_Xbox::supportsHueTexture(texture);
            hueTextureRejected = !gpuHue;
            rejectedHueTexture = hueTextureRejected ? texture : nullptr;
        }
    }
    const bool eligibleHue = gpuHue;
    if (eligibleHue) {
        residentHueTexture = acquireEffectTexture(params, true);
        if (residentHueTexture) gpuHue = false;
    }
#if defined(SE_XBOX_TRACE_RENDERER) && defined(SE_NV2A_PROFILE)
    if (hasColor && !eligibleHue) {
        static uint32_t fallbacks = 0, lastReport = 0;
        const uint32_t frame = Renderer_Xbox::getFrameCounter();
        ++fallbacks;
        if (fallbacks == 1 || frame - lastReport >= 120) {
            char message[256];
            std::snprintf(message, sizeof(message),
                          "NV2A_HYBRID_CPU: draws=%u frame=%u brightness=%d mesh=%d pixelate=%d subrect=%d textureRejected=%d format=%u data=%d width=%d height=%d tiles=%u",
                          fallbacks, frame, params.brightness, hasWhirl || hasFisheye || hasMosaic,
                          hasPixelate, params.subrect != nullptr, hueTextureRejected,
                          rejectedHueTexture ? rejectedHueTexture->format : 0,
                          rejectedHueTexture && rejectedHueTexture->data != nullptr,
                          rejectedHueTexture ? rejectedHueTexture->texWidth : 0,
                          rejectedHueTexture ? rejectedHueTexture->texHeight : 0,
                          static_cast<unsigned>(tiles.size()));
            NV2A_LOG(message);
            lastReport = frame;
        }
    }
#endif
    if (gpuHue && !tiles.empty()) {
        renderTiled(params, true);
        return;
    }
#endif
    const uint32_t currentFrame = Renderer_Xbox::getFrameCounter();

    if (!hasEffects && !tiles.empty()) {
#ifdef SE_NV2A_PROFILE
        if (fxTraceWasActive) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "FX_TRACE_CLEAR: image=%p path=tiled color100=%d pixelate100=%d",
                          (void *)this,
                          static_cast<int>(std::lround(params.colorEffect * 100.0f)),
                          static_cast<int>(std::lround(params.pixelateEffect * 100.0f)));
            NV2A_LOG(buf);
        }

        fxTraceWasActive = false;
        fxTraceLastActiveTex = texture;
#endif

        if (effectSlots[0].lastUsedFrame != 0 &&
            currentFrame - effectSlots[0].lastUsedFrame > 60) {
            releaseEffects();
        }

        renderTiled(params);
        return;
    }

    if (!hasEffects) {
        if (effectSlots[0].lastUsedFrame != 0 && currentFrame - effectSlots[0].lastUsedFrame > 60) {
            releaseEffects();
        }
    }

    const bool hasMeshEffects = (hasWhirl || hasFisheye || hasMosaic);
    NV2ATexture *activeTex = texture;
#ifdef SE_XBOX_NV2A_HYBRID_HUE
    if (residentHueTexture) activeTex = residentHueTexture;
#endif
    bool needsPixelateTexture = false;
    bool pixelateBaked = false;

    if (hasPixelate) {
        int gw = 0, gh = 0;
        if (computePixelateDims(params, imgData.width, imgData.height, imgData.scale, gw, gh)) {
            const bool smallGrid = (gw * gh) <= PIXELATE_MESH_MAX_CELLS;
            if (hasMeshEffects || hasColor || (params.subrect == nullptr && !smallGrid)) {
                needsPixelateTexture = true;
            }
        }
    }

    if ((hasColor || needsPixelateTexture)
#ifdef SE_XBOX_NV2A_HYBRID_HUE
        && !gpuHue && !residentHueTexture
#endif
    ) {
        NV2ATexture *effTex = acquireEffectTexture(params);
        if (effTex) {
            activeTex = effTex;
            pixelateBaked = hasPixelate &&
                            needsPixelateTexture &&
                            !hasMeshEffects &&
                            effTex != texture;
        }
    }

    // Tiled images have texture == nullptr. If whirl/fisheye/mosaic is active and we don't
    // already have an effect texture, bake a bounded single-texture composite via
    // acquireEffectTexture() so renderDeformedMesh() / renderMosaic() can actually run.
    if (!activeTex && !tiles.empty() && (hasMeshEffects || hasPixelate)) {
        ImageRenderParams bakeParams = params;
        if (!hasColor && !needsPixelateTexture) {
            bakeParams.pixelateEffect = 0.0f;
        }
        NV2ATexture *effTex = acquireEffectTexture(bakeParams);
        if (effTex && effTex != texture) {
            activeTex = effTex;
        }
    }

    // Determine the exact scale mode passed to the standard drawQuad
    const NV2AScaleMode drawScaleMode =
        hasPixelate
            ? NV2AScaleMode::Nearest
            : ((hasColor && activeTex != texture)
                   ? NV2AScaleMode::Linear
                   : (activeTex
                          ? activeTex->scaleMode
                          : NV2AScaleMode::PixelArt));

#ifdef SE_NV2A_PROFILE
    // --- Integer-Only Transition Trace Block ---
    const bool traceActive = hasPixelate || hasColor;
    const bool traceChanged =
        !fxTraceInitialized ||
        traceActive != fxTraceWasActive ||
        activeTex != fxTraceLastActiveTex ||
        drawScaleMode != fxTraceLastScaleMode;

    if (traceChanged && (traceActive || fxTraceWasActive)) {
        const int color100 = static_cast<int>(std::lround(params.colorEffect * 100.0f));
        const int pixelate100 = static_cast<int>(std::lround(params.pixelateEffect * 100.0f));
        const bool activeIsOriginal = (activeTex == texture);
        const bool usesEffectTexture = (activeTex && activeTex != texture);
        const int originalScale = texture ? static_cast<int>(texture->scaleMode) : -1;
        const int requestedScale = static_cast<int>(drawScaleMode);
        const int effectW = usesEffectTexture
                                ? static_cast<int>(std::lround(activeTex->swizzled || activeTex->isDXT ? activeTex->texWidth * activeTex->uScale : activeTex->uScale))
                                : 0;
        const int effectH = usesEffectTexture
                                ? static_cast<int>(std::lround(activeTex->swizzled || activeTex->isDXT ? activeTex->texHeight * activeTex->vScale : activeTex->vScale))
                                : 0;
        const unsigned int effectBytes = usesEffectTexture
                                             ? static_cast<unsigned int>(activeTex->allocationSize)
                                             : 0;

        char buf[384];
        std::snprintf(buf, sizeof(buf),
                      "FX_TRACE: image=%p original=%p active=%p "
                      "src=%dx%d effect=%dx%d effectBytes=%u "
                      "color100=%d pixelate100=%d hasColor=%d hasPixelate=%d "
                      "activeOriginal=%d effectTexture=%d pixelateBaked=%d "
                      "requestedScale=%d originalScale=%d",
                      (void *)this, (void *)texture, (void *)activeTex,
                      imgData.width, imgData.height, effectW, effectH, effectBytes,
                      color100, pixelate100,
                      (int)hasColor, (int)hasPixelate,
                      (int)activeIsOriginal, (int)usesEffectTexture,
                      (int)pixelateBaked, requestedScale, originalScale);
        NV2A_LOG(buf);
    }

    fxTraceInitialized = true;
    fxTraceWasActive = traceActive;
    fxTraceLastActiveTex = activeTex;
    fxTraceLastScaleMode = drawScaleMode;
    // ------------------------------------------
#endif

    if (!activeTex) {
        if (!tiles.empty()) {
            renderTiled(params);
        }
        return;
    }

    if (hasWhirl || hasFisheye) {
        renderDeformedMesh(params, activeTex, hasWhirl, hasFisheye, hasMosaic);
        return;
    }

    if (hasMosaic) {
        renderMosaic(params, activeTex);
        return;
    }

    if (hasPixelate && !pixelateBaked) {
        renderPixelate(params, activeTex);
        return;
    }

    const float x = params.x;
    const float y = params.y;
    const int brightness = params.brightness;
    const double rotationRad = params.rotation;
    const float scale = params.scale;
    const float opacity = params.opacity;

    if (opacity <= 0.001f) return;
    const uint8_t alpha = static_cast<uint8_t>(opacity * 255);
    if (alpha == 0) return;

    float renderW = (imgData.width / imgData.scale) * scale * params.stretchX;
    float renderH = (imgData.height / imgData.scale) * scale * params.stretchY;
    float renderX = params.centered ? (x - renderW / 2.0f) : x;
    float renderY = params.centered ? (y - renderH / 2.0f) : y;

    const double rotationDeg = Math::radiansToDegrees(rotationRad);
    const bool isCardinalRotation = std::fmod(std::abs(rotationDeg), 90.0) < 0.001 || std::fmod(std::abs(rotationDeg), 90.0) > 89.999;
    if (isCardinalRotation) {
        // snap by edges (not x/w independently) so neighbouring tiles share edges
        float snapX, snapY, snapW, snapH;
        PixelSnap::span(renderX, renderW, snapX, snapW);
        PixelSnap::span(renderY, renderH, snapY, snapH, true);
        renderW = std::max(1.0f, std::round(snapX + snapW) - std::round(snapX));
        renderH = std::max(1.0f, std::round(snapY + snapH) - std::round(snapY));
        renderX = std::round(snapX);
        renderY = std::round(snapY);
    }

    float subX = 0.0f, subY = 0.0f;
    float subW = static_cast<float>(imgData.width), subH = static_cast<float>(imgData.height);
    if (params.subrect != nullptr) {
        subX = static_cast<float>(params.subrect->x);
        subY = static_cast<float>(params.subrect->y);
        subW = static_cast<float>(params.subrect->w);
        subH = static_cast<float>(params.subrect->h);
    }
    if (subW <= 0 || subH <= 0) return;

    float u0 = (subX / static_cast<float>(imgData.width)) * activeTex->uScale;
    float v0 = (subY / static_cast<float>(imgData.height)) * activeTex->vScale;
    float u1 = ((subX + subW) / static_cast<float>(imgData.width)) * activeTex->uScale;
    float v1 = ((subY + subH) / static_cast<float>(imgData.height)) * activeTex->vScale;

    if (params.flip) {
        std::swap(u0, u1);
    }

    const float centerX = renderX + renderW / 2.0f;
    const float centerY = renderY + renderH / 2.0f;
    const float cosA = static_cast<float>(std::cos(rotationRad));
    const float sinA = static_cast<float>(std::sin(rotationRad));

    auto rotatePoint = [&](float px, float py) -> std::pair<float, float> {
        float dx = px - centerX;
        float dy = py - centerY;
        return {centerX + dx * cosA - dy * sinA, centerY + dx * sinA + dy * cosA};
    };

    auto p_tl = rotatePoint(renderX, renderY);
    auto p_tr = rotatePoint(renderX + renderW, renderY);
    auto p_br = rotatePoint(renderX + renderW, renderY + renderH);
    auto p_bl = rotatePoint(renderX, renderY + renderH);

    if (isCardinalRotation) {
        p_tl.first = std::round(p_tl.first);
        p_tl.second = std::round(p_tl.second);
        p_tr.first = std::round(p_tr.first);
        p_tr.second = std::round(p_tr.second);
        p_br.first = std::round(p_br.first);
        p_br.second = std::round(p_br.second);
        p_bl.first = std::round(p_bl.first);
        p_bl.second = std::round(p_bl.second);
    }

    auto drawQuad = [&](uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, NV2ABlendMode blendMode) {
        NV2AVertex verts[6] = {
            {{p_tl.first, p_tl.second}, {cr, cg, cb, ca}, {u0, v0}},
            {{p_tr.first, p_tr.second}, {cr, cg, cb, ca}, {u1, v0}},
            {{p_br.first, p_br.second}, {cr, cg, cb, ca}, {u1, v1}},
            {{p_tl.first, p_tl.second}, {cr, cg, cb, ca}, {u0, v0}},
            {{p_br.first, p_br.second}, {cr, cg, cb, ca}, {u1, v1}},
            {{p_bl.first, p_bl.second}, {cr, cg, cb, ca}, {u0, v1}}};

#ifdef SE_XBOX_NV2A_HYBRID_HUE
        if (gpuHue) {
            nv2aRenderer->drawHueQuad(activeTex, drawScaleMode, verts, params.colorEffect);
            return;
        }
#endif
        nv2aRenderer->bindTexture(activeTex, drawScaleMode);
        nv2aRenderer->setBlendMode(blendMode);
#ifdef SE_XBOX_NV2A_HARDWARE_COLOR_ADJUSTMENTS
        if (brightness > 0 && blendMode == NV2ABlendMode::Blend) {
            const auto amount = static_cast<uint8_t>(255.0f * std::clamp(brightness * 0.01f, 0.0f, 1.0f));
            nv2aRenderer->drawBrightnessTriangles(verts, 6, amount);
            return;
        }
#endif
        nv2aRenderer->drawTriangles(verts, 6);
    };

    if (brightness > 0) {
        float b = brightness * 0.01f;
        drawQuad(255, 255, 255, alpha, NV2ABlendMode::Blend);
#ifndef SE_XBOX_NV2A_HARDWARE_COLOR_ADJUSTMENTS
        uint8_t addA = static_cast<uint8_t>(255.0f * b * opacity);
        if (addA > 0) {
            drawQuad(255, 255, 255, addA, NV2ABlendMode::Add);
        }
#endif
    } else if (brightness < 0) {
        float b = brightness * 0.01f;
        uint8_t dim = static_cast<uint8_t>(255.0f * std::clamp(1.0f + b, 0.0f, 1.0f));
        drawQuad(dim, dim, dim, alpha, NV2ABlendMode::Blend);
    } else {
        drawQuad(255, 255, 255, alpha, NV2ABlendMode::Blend);
    }
}

void Image_Xbox::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    if (!texture) return;
    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!nv2aRenderer) return;

    float destX = static_cast<float>(xPos - (centered ? width / 2.0f : 0));
    float destY = static_cast<float>(yPos - (centered ? height / 2.0f : 0));
    destX = std::round(destX);
    destY = std::round(destY);
    const float srcPadding = std::max(1.0f, std::min(std::min(static_cast<float>(padding), getWidth() / 2.0f), static_cast<float>(getHeight()) / 2.0f));

    const float srcCenterWidth = std::max(0.0f, imgData.width - 2 * srcPadding);
    const float srcCenterHeight = std::max(0.0f, imgData.height - 2 * srcPadding);

    const float dstCenterWidth = std::max(0.0f, static_cast<float>(width) - 2 * srcPadding);
    const float dstCenterHeight = std::max(0.0f, static_cast<float>(height) - 2 * srcPadding);

    float sx[4] = {0, srcPadding, srcPadding + srcCenterWidth, static_cast<float>(imgData.width)};
    float sy[4] = {0, srcPadding, srcPadding + srcCenterHeight, static_cast<float>(imgData.height)};

    float dx[4] = {destX, destX + srcPadding, destX + srcPadding + dstCenterWidth, destX + static_cast<float>(width)};
    float dy[4] = {destY, destY + srcPadding, destY + srcPadding + dstCenterHeight, destY + static_cast<float>(height)};

    std::vector<NV2AVertex> verts;
    verts.reserve(9 * 6);

    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            float x0 = dx[col], x1 = dx[col + 1];
            float y0 = dy[row], y1 = dy[row + 1];
            if (x1 <= x0 || y1 <= y0) continue;

            float u0 = (sx[col] / static_cast<float>(imgData.width)) * texture->uScale;
            float v0 = (sy[row] / static_cast<float>(imgData.height)) * texture->vScale;
            float u1 = (sx[col + 1] / static_cast<float>(imgData.width)) * texture->uScale;
            float v1 = (sy[row + 1] / static_cast<float>(imgData.height)) * texture->vScale;

            NV2AVertex quad[6] = {
                {{x0, y0}, {255, 255, 255, 255}, {u0, v0}},
                {{x1, y0}, {255, 255, 255, 255}, {u1, v0}},
                {{x1, y1}, {255, 255, 255, 255}, {u1, v1}},
                {{x0, y0}, {255, 255, 255, 255}, {u0, v0}},
                {{x1, y1}, {255, 255, 255, 255}, {u1, v1}},
                {{x0, y1}, {255, 255, 255, 255}, {u0, v1}}};
            for (int k = 0; k < 6; ++k)
                verts.push_back(quad[k]);
        }
    }

    if (!verts.empty()) {
        nv2aRenderer->bindTexture(texture, texture->scaleMode);
        nv2aRenderer->setBlendMode(NV2ABlendMode::Blend);
        nv2aRenderer->drawTriangles(verts.data(), verts.size());
    }
}

void *Image_Xbox::getNativeTexture() {
    if (!tiles.empty()) return tiles[0].texture;
    return texture;
}

nonstd::expected<void, std::string> Image_Xbox::loadTextureWithRetry() {
    compactUpload = false;
    std::string failure = "Texture upload failed";
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        try {
            if (!cachedNative && !imgData.pixels && reloadInfo.valid && !reloadSourcePixels()) {
                failure = "Could not reload texture source pixels";
            } else {
                const auto result = setInitialTexture();
                if (result.has_value()) return {};
                failure = result.error();
            }
        } catch (const std::bad_alloc &) {
            failure = "No memory while preparing texture";
        }
        destroyTiles();
        if (texture && nv2aRenderer) nv2aRenderer->destroyTexture(texture);
        if (attempt == 3) break;
        reclaimTextureUploadMemory(nv2aRenderer, this, attempt > 0);
        compactUpload = true;
        // Allocation failure does not invalidate a cache. Retry its payload after
        // reclamation instead of forcing a much larger source-image decode.
        if (cachedNative) continue;
        if (!imgData.pixels) continue;
        if (attempt > 0) {
            if (imgData.width <= 1 && imgData.height <= 1) break;
            int width, height;
            auto *pixels = Image::resizeRaster(static_cast<unsigned char *>(imgData.pixels),
                                               imgData.width, imgData.height, width, height, this);
            if (!pixels) break;
            Log::logWarning("Texture allocation retry: reducing " + cachedAssetPath + " from " +
                            std::to_string(imgData.width) + "x" + std::to_string(imgData.height) + " to " +
                            std::to_string(width) + "x" + std::to_string(height));
            imgData.scale *= static_cast<float>(width) / imgData.width;
            free(imgData.pixels);
            imgData.pixels = pixels;
            imgData.width = width;
            imgData.height = height;
            imgData.pitch = width * 4;
            alphaMask.clear();
            alpha8.clear();
            alphaMaskPitch = 0;
        } else {
            Log::logWarning("Texture allocation retry: reclaiming unused costumes and selecting compressed storage for " + cachedAssetPath);
        }
    }
    // The image itself decoded fine, so it can still load once there is room.
    return nonstd::make_unexpected("No memory for texture: " + failure);
}

nonstd::expected<void, std::string> Image_Xbox::setInitialTexture() {
    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!nv2aRenderer) return nonstd::make_unexpected("No NV2A renderer");

    if (cachedNative) {
        bool corrupt = true;
        const auto loaded = uploadCachedPayload(corrupt);
        if (loaded.has_value()) return {};
        NV2A_LOG("Texture cache not used for " + cachedAssetPath + ": " + loaded.error());
        if (!corrupt) return nonstd::make_unexpected("Native texture allocation failed: " + loaded.error());
        if (!dropCachedTexture(true)) return nonstd::make_unexpected("Unusable cached texture, and the image failed to decode");
    }

    if (!imgData.pixels || imgData.width <= 0 || imgData.height <= 0)
        return nonstd::make_unexpected("Missing NV2A source pixels");

    const int maxDim = getMaxTextureDim();
    while (imgData.width > maxDim || imgData.height > maxDim) {
        int dw, dh;
        unsigned char *downscaled = Image::resizeRaster(static_cast<unsigned char *>(imgData.pixels),
                                                        imgData.width, imgData.height, dw, dh, this);
        if (!downscaled) break;
        imgData.scale *= static_cast<float>(dw) / static_cast<float>(imgData.width);
        free(imgData.pixels);
        imgData.pixels = downscaled;
        imgData.width = dw;
        imgData.height = dh;
        imgData.pitch = dw * 4;
    }

    if (imgData.width > TILE_THRESHOLD || imgData.height > TILE_THRESHOLD) return buildTiles();

    bool isOpaqueImg = true;
    bool isBinaryAlpha = true;
    const uint8_t *src = static_cast<const uint8_t *>(imgData.pixels);
    for (int y = 0; y < imgData.height; y++) {
        const uint8_t *row = src + static_cast<size_t>(y) * imgData.pitch;
        for (int x = 0; x < imgData.width; x++) {
            const uint8_t a = row[x * 4 + 3];
            if (a != 255) {
                isOpaqueImg = false;
                if (a != 0) isBinaryAlpha = false;
            }
        }
    }

    const size_t area = static_cast<size_t>(imgData.width) * imgData.height;
    const uint32_t codec16 = isOpaqueImg ? CODEC_RGB565 : (isBinaryAlpha ? CODEC_ARGB1555 : CODEC_ARGB4444);
    const uint32_t codecDXT = (isOpaqueImg || isBinaryAlpha) ? CODEC_DXT1 : CODEC_DXT5;
    const auto dxtFormat = codecDXT == CODEC_DXT1 ? XboxTextureBudget::Format::DXT1 : XboxTextureBudget::Format::DXT5;
    const bool cache = willWriteCache() && !compactUpload;
    const bool allow32Bit = !compactUpload && qualityAllows32Bit(quality, area) &&
                            textureModeFits(imgData.width, imgData.height, XboxTextureBudget::Format::RGBA32, false, cache);
    const bool allow16Bit = !compactUpload && qualityAllows16Bit(quality, area) &&
                            textureModeFits(imgData.width, imgData.height, XboxTextureBudget::Format::Raw16, false, cache);
    const bool prefer32Bit = allow32Bit && qualityPrefers32Bit(quality, area);
    const bool prefer16Bit = allow16Bit && qualityPrefers16Bit(quality, area, isSVGImage, imgData.scale);
    const bool highQualDxt = qualityHighDxt(quality, isSVGImage, imgData.scale);
    const auto single = XboxTextureBudget::project(imgData.width, imgData.height, dxtFormat, false, cache);
    const auto tiled = XboxTextureBudget::project(imgData.width, imgData.height, dxtFormat, true, cache);
    const bool pressure = compactUpload || !textureModeFits(imgData.width, imgData.height, XboxTextureBudget::Format::Raw16, false, cache) ||
                          !XboxTextureBudget::fits(single, getAvailablePhysicalMemory(), textureMemoryReserve());
    if ((imgData.width > TILE_SIZE || imgData.height > TILE_SIZE) &&
        ((pressure && tiled.largestAllocation < single.largestAllocation) || tiled.peak < single.peak)) {
        return buildTiles();
    }

    // Whatever ends up uploaded is also what goes in the cache file.
    std::vector<EncodedTile> encoded(1);
    EncodedTile &enc = encoded[0];
    enc.w = imgData.width;
    enc.h = imgData.height;
    auto uploaded = [&](uint32_t codec, std::vector<uint8_t> data) -> nonstd::expected<void, std::string> {
        enc.codec = codec;
        if (codec == CODEC_RGBA32) {
            enc.rgba = src;
            enc.rgbaPitch = imgData.pitch;
        } else {
            enc.data = std::move(data);
        }
        if (!compactUpload) storeInCache(false, encoded);
        encoded.clear();
        encoded.shrink_to_fit();
        if (reloadInfo.valid) {
            populateAlphaMaskFromRgba(src, imgData.width, imgData.height, imgData.pitch, isOpaque, alphaMask, alphaMaskPitch);
            if (isOpaque || !alphaMask.empty()) freePixels();
        }
        return {};
    };

    if (prefer32Bit) {
        texture = createRawTexture(nv2aRenderer, imgData.width, imgData.height,
                                   CODEC_RGBA32, src, this, imgData.pitch);
        if (texture) return uploaded(CODEC_RGBA32, {});
    }

    if (prefer16Bit) {
        auto packed = encodeRegionCache(src, imgData.pitch, imgData.width, imgData.height,
                                        0, 0, imgData.width, imgData.height, codec16, isOpaqueImg, false);
        texture = packed.empty() ? nullptr : createRawTexture(nv2aRenderer, imgData.width, imgData.height, codec16, packed.data(), this);
        if (texture) return uploaded(codec16, std::move(packed));
    }

    // DXT is the compact path for textures that are being downscaled at render time, when
    // Low texture quality is selected on large assets, or when the contiguous heap is tight.
    auto dxtData = encodeRegionDXT(src, imgData.pitch, imgData.width, imgData.height,
                                   0, 0, imgData.width, imgData.height, codecDXT,
                                   isOpaqueImg, highQualDxt);
    texture = dxtData.empty() ? nullptr : createDXTTexture(nv2aRenderer, imgData.width, imgData.height, codecDXT, dxtData.data(), this);
    if (texture) return uploaded(codecDXT, std::move(dxtData));

    if (!prefer16Bit && allow16Bit) {
        auto packed = encodeRegionCache(src, imgData.pitch, imgData.width, imgData.height,
                                        0, 0, imgData.width, imgData.height, codec16, isOpaqueImg, false);
        texture = packed.empty() ? nullptr : createRawTexture(nv2aRenderer, imgData.width, imgData.height, codec16, packed.data(), this);
        if (texture) return uploaded(codec16, std::move(packed));
    }

    if (!prefer32Bit && allow32Bit) {
        texture = createRawTexture(nv2aRenderer, imgData.width, imgData.height,
                                   CODEC_RGBA32, src, this, imgData.pitch);
        if (texture) return uploaded(CODEC_RGBA32, {});
    }

    if (imgData.width > TILE_SIZE || imgData.height > TILE_SIZE) {
        reclaimTextureUploadMemory(nv2aRenderer, this);
        return buildTiles();
    }
    return nonstd::make_unexpected("Failed to create NV2A texture");
}

// The RAM model decides the maximum texture size and which formats get picked, so 64MB and 128MB consoles keep
// separate cache files.
static const char *xboxCacheVariant() {
    return OS::isEnhancedPlatform() ? "_x128" : "_x64";
}

std::string Image_Xbox::cacheVariant() const {
    return xboxCacheVariant();
}

bool Image_Xbox::prefersCompactCache(int width, int height, size_t payloadBytes, uint8_t quality) const {
    const size_t area = static_cast<size_t>(width) * height;
    if (payloadBytes >= area * 4) return !qualityAllows32Bit(quality, area) || !textureModeFits(width, height, XboxTextureBudget::Format::RGBA32, false, false, true);
    if (payloadBytes >= area * 2) return !qualityAllows16Bit(quality, area) || !textureModeFits(width, height, XboxTextureBudget::Format::Raw16, false, false, true);
    return false; // already compressed
}

// Compressing an uncompressed cache file takes longer than reading it, so the result is kept next to it.
void Image_Xbox::storeCompactCache(const std::vector<uint8_t> &mask, const std::vector<EncodedTile> &encoded) {
    if (cacheKey.empty() || hasTextureCacheFile(compactCacheKey(cacheKey))) return;
    size_t total = sizeof(XboxCacheInfo) + mask.size();
    for (const EncodedTile &enc : encoded)
        total += sizeof(XBTTileHeader) + enc.data.size();

    // CacheWriter names the file after the image's key, and leaves images alone that came from the cache.
    const std::string key = cacheKey;
    cacheKey = compactCacheKey(key);
    loadedFromCache = false;
    {
        CacheWriter cache(*this, imgData.width, imgData.height, total);
        const XboxCacheInfo info{1u, static_cast<uint32_t>(encoded.size()), static_cast<uint32_t>(mask.size())};
        bool ok = cache.ok() && cache.write(&info, sizeof(info)) && (mask.empty() || cache.write(mask.data(), mask.size()));
        for (const EncodedTile &enc : encoded) {
            const XBTTileHeader th{enc.x, enc.y, enc.w, enc.h, static_cast<uint32_t>(enc.data.size()), enc.codec};
            ok = ok && cache.write(&th, sizeof(th)) && cache.write(enc.data.data(), enc.data.size());
        }
        if (ok) cache.finish();
    }
    cacheKey = key;
    loadedFromCache = true;
}

void Image_Xbox::storeInCache(bool tiled, const std::vector<EncodedTile> &encoded) {
    if (!willWriteCache() || encoded.empty() || !imgData.pixels) return;

    const size_t maskPitch = (static_cast<size_t>(imgData.width) + 7) / 8;
    const size_t maskBytes = isOpaque ? 0 : maskPitch * imgData.height;
    size_t total = sizeof(XboxCacheInfo) + maskBytes;
    for (const EncodedTile &enc : encoded) {
        const size_t bytes = expectedCacheDataSize(enc.w, enc.h, enc.codec);
        if (bytes == 0 || (!enc.rgba && enc.data.size() != bytes)) return;
        total += sizeof(XBTTileHeader) + bytes;
    }

    CacheWriter cache(*this, imgData.width, imgData.height, total);
    if (!cache.ok()) return;

    const XboxCacheInfo info{tiled ? 1u : 0u, static_cast<uint32_t>(encoded.size()), static_cast<uint32_t>(maskBytes)};
    if (!cache.write(&info, sizeof(info))) return;

    if (maskBytes) {
        std::vector<uint8_t> maskRow(maskPitch);
        for (int y = 0; y < imgData.height; y++) {
            const uint8_t *row = static_cast<const uint8_t *>(imgData.pixels) + static_cast<size_t>(y) * imgData.pitch;
            std::fill(maskRow.begin(), maskRow.end(), 0);
            for (int x = 0; x < imgData.width; x++)
                if (row[x * 4 + 3] != 0) maskRow[x >> 3] |= static_cast<uint8_t>(1u << (x & 7));
            if (!cache.write(maskRow.data(), maskPitch)) return;
        }
    }

    for (const EncodedTile &enc : encoded) {
        XBTTileHeader th{enc.x, enc.y, enc.w, enc.h, static_cast<uint32_t>(expectedCacheDataSize(enc.w, enc.h, enc.codec)), enc.codec};
        if (!cache.write(&th, sizeof(th))) return;
        if (enc.rgba) {
            for (int y = 0; y < enc.h; y++)
                if (!cache.write(enc.rgba + static_cast<size_t>(y) * enc.rgbaPitch, static_cast<size_t>(enc.w) * 4)) return;
        } else if (!cache.write(enc.data.data(), enc.data.size())) {
            return;
        }
    }
    cache.finish();
}

nonstd::expected<void, std::string> Image_Xbox::uploadCachedPayload(bool &corrupt) {
    corrupt = true;
    const uint8_t *p = static_cast<const uint8_t *>(imgData.pixels);
    size_t left = cachePayloadBytes;
    auto take = [&](void *dst, size_t bytes) {
        if (bytes > left) return false;
        if (bytes) std::memcpy(dst, p, bytes);
        p += bytes;
        left -= bytes;
        return true;
    };

    XboxCacheInfo info{};
    if (!p || !take(&info, sizeof(info))) return nonstd::make_unexpected("truncated");

    const int width = imgData.width;
    const int height = imgData.height;
    if (width > getMaxTextureDim() || height > getMaxTextureDim()) return nonstd::make_unexpected("too large for this console");

    const size_t maskPitch = (static_cast<size_t>(width) + 7) / 8;
    const size_t expectedMask = isOpaque ? 0 : maskPitch * height;
    const uint32_t expectedTiles = info.isTiled ? static_cast<uint32_t>(((width + TILE_SIZE - 1) / TILE_SIZE) * ((height + TILE_SIZE - 1) / TILE_SIZE)) : 1;
    if (info.isTiled > 1 || info.numTiles != expectedTiles || info.maskBytes != expectedMask) return nonstd::make_unexpected("bad layout");

    std::vector<uint8_t> mask(info.maskBytes);
    if (!take(mask.data(), info.maskBytes)) return nonstd::make_unexpected("truncated mask");

    // Raw formats are higher quality but can fragment the 64MB contiguous heap. If the current memory budget or
    // runtime texture quality setting no longer permits one, transcode to DXT in bounded tiles.
    const size_t area = static_cast<size_t>(width) * height;
    const bool allowRGBA32 = !compactUpload && qualityAllows32Bit(quality, area) &&
                             textureModeFits(width, height, XboxTextureBudget::Format::RGBA32, info.isTiled != 0, false, true);
    const bool allowRaw16 = !compactUpload && qualityAllows16Bit(quality, area) &&
                            textureModeFits(width, height, XboxTextureBudget::Format::Raw16, info.isTiled != 0, false, true);

    NV2ATexture *loadedTexture = nullptr;
    std::vector<Tile> loadedTiles;
    // Keep partial uploads owned even when encoding/eviction throws bad_alloc.
    struct UploadGuard {
        Renderer_Xbox *renderer;
        NV2ATexture *&single;
        std::vector<Tile> &tiles;
        ~UploadGuard() {
            renderer->destroyTexture(single);
            for (Tile &tile : tiles) renderer->destroyTexture(tile.texture);
        }
    } guard{nv2aRenderer, loadedTexture, loadedTiles};
    loadedTiles.reserve(size_t((width + TILE_SIZE - 1) / TILE_SIZE) * ((height + TILE_SIZE - 1) / TILE_SIZE));
    auto fail = [&](bool isCorrupt, const char *why) -> nonstd::expected<void, std::string> {
        corrupt = isCorrupt;
        return nonstd::make_unexpected(why);
    };

    std::vector<EncodedTile> compressed;
    const int columns = info.isTiled ? (width + TILE_SIZE - 1) / TILE_SIZE : 1;
    for (uint32_t i = 0; i < info.numTiles; ++i) {
        XBTTileHeader th{};
        if (!take(&th, sizeof(th))) return fail(true, "truncated tile");

        const int expectedX = info.isTiled ? static_cast<int>(i % columns) * TILE_SIZE : 0;
        const int expectedY = info.isTiled ? static_cast<int>(i / columns) * TILE_SIZE : 0;
        const int expectedW = std::min(info.isTiled ? TILE_SIZE : width, width - expectedX);
        const int expectedH = std::min(info.isTiled ? TILE_SIZE : height, height - expectedY);
        if (!(isDXTCodec(th.codec) || isRawCodec(th.codec)) || th.x != expectedX || th.y != expectedY ||
            th.w != expectedW || th.h != expectedH) return fail(true, "bad tile");
        const size_t expectedSize = expectedCacheDataSize(expectedW, expectedH, th.codec);
        if (expectedSize == 0 || th.dataSize != expectedSize || th.dataSize > left) return fail(true, "bad tile size");

        const bool compactRaw = (th.codec == CODEC_RGBA32 && !allowRGBA32) ||
                                (isRawCodec(th.codec) && th.codec != CODEC_RGBA32 && !allowRaw16);
        const bool splitDXT = isDXTCodec(th.codec) && compactUpload &&
                              (th.w > TILE_SIZE || th.h > TILE_SIZE);
        if (compactRaw || splitDXT) {
            for (int y = 0; y < th.h; y += TILE_SIZE) {
                for (int x = 0; x < th.w; x += TILE_SIZE) {
                    const int w = std::min(TILE_SIZE, th.w - x);
                    const int h = std::min(TILE_SIZE, th.h - y);
                    NV2ATexture *t = nullptr;
                    if (splitDXT) {
                        const int pitch = dxtPitch(th.w, th.codec);
                        const uint8_t *blocks = p + size_t(y / 4) * pitch + (x / 4) * dxtBlockBytes(th.codec);
                        t = createDXTTexture(nv2aRenderer, w, h, th.codec, blocks, this, pitch);
                    } else {
                        auto rgba = decodeRawCacheRegion(p, th.w, th.codec, x, y, w, h);
                        bool opaque = true, binary = true;
                        for (size_t i = 3; i < rgba.size(); i += 4) {
                            if (rgba[i] != 255) opaque = false;
                            if (rgba[i] != 0 && rgba[i] != 255) binary = false;
                        }
                        const uint32_t codec = binary ? CODEC_DXT1 : CODEC_DXT5;
                        auto packed = encodeRegionDXT(rgba.data(), w * 4, w, h, 0, 0, w, h, codec, opaque, false);
                        if (!packed.empty()) t = createDXTTexture(nv2aRenderer, w, h, codec, packed.data(), this);
                        if (!compactUpload) compressed.push_back({th.x + x, th.y + y, w, h, codec, std::move(packed)});
                    }
                    if (!t) return fail(false, "compact cached tile allocation failed");
                    loadedTiles.push_back(Tile{t, th.x + x, th.y + y, w, h});
                }
            }
            p += th.dataSize;
            left -= th.dataSize;
            continue;
        }

        NV2ATexture *t = isDXTCodec(th.codec)
                             ? createDXTTexture(nv2aRenderer, th.w, th.h, th.codec, p, this)
                             : createRawTexture(nv2aRenderer, th.w, th.h, th.codec, p, this);
        p += th.dataSize;
        left -= th.dataSize;
        if (!t) return fail(false, "texture allocation failed");

        if (!info.isTiled) {
            loadedTexture = t;
        } else {
            Tile tile;
            tile.x = th.x;
            tile.y = th.y;
            tile.w = th.w;
            tile.h = th.h;
            tile.texture = t;
            loadedTiles.push_back(tile);
        }
    }
    if (left != 0) return fail(true, "trailing data");
    const size_t gridTiles = size_t((width + TILE_SIZE - 1) / TILE_SIZE) * ((height + TILE_SIZE - 1) / TILE_SIZE);
    if (compressed.size() == gridTiles) storeCompactCache(mask, compressed);
    compressed = {};

    freePixels(); // the payload
    cachedNative = false;
    imgData.pitch = width * 4;
    alphaMaskPitch = mask.empty() ? 0 : static_cast<int>(maskPitch);
    alphaMask = std::move(mask);
    texture = loadedTexture;
    loadedTexture = nullptr;
    tiles = std::move(loadedTiles);
    loadedTiles.clear();
    return {};
}

static void *extractProjectAsset(const std::string &assetName, size_t &outSize) {
    if (void *extra = ExtensionAssets::copyToHeap(assetName, &outSize)) return extra;
    if (Unzip::loader) {
        void *data = Unzip::loader->getAsset(assetName, &outSize);
        if (data) return data;
    }
    std::string fullPath;
    if (Unzip::UnpackedInSD) fullPath = Unzip::filePath + assetName;
    else fullPath = OS::getScratchFolderLocation() + "project/" + assetName;

    FILE *f = fopen(fullPath.c_str(), "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return nullptr;
    }
    void *buf = malloc(sz);
    if (!buf) {
        fclose(f);
        return nullptr;
    }
    if (fread(buf, 1, sz, f) != static_cast<size_t>(sz)) {
        free(buf);
        fclose(f);
        return nullptr;
    }
    fclose(f);
    outSize = static_cast<size_t>(sz);
    return buf;
}

static void freeProjectAsset(void *ptr) {
    if (!ptr) return;
    if (Unzip::zipArchive) {
        Unzip::zipArchive->freeHeap(ptr);
        return;
    }
    free(ptr);
}

void Image_Xbox::precacheProjectTextures() {
    // Builds every bitmap costume once so its cache file exists before the project starts. Images that are already
    // cached are skipped without being read. SVGs are left out: their size depends on the sprite when it loads.
    const std::string variant = xboxCacheVariant();
    constexpr size_t largeFile = 512 * 1024;
    std::unordered_set<std::string> counted;
    size_t totalBytes = 0;
    bool cachingStateSet = false;

    auto precacheCostume = [&](const Costume &costume) {
        if (costume.isSVG || costume.fullName.empty()) return;
        const bool halfQuality = Scratch::bitmapHalfQuality && costume.bitmapResolution == 2; // as loadCurrentCostumeImage()
        const std::string key = Image::textureCacheKey(costume.fullName, true, halfQuality, 1.0f, variant);
        if (key.empty()) return;
        if (s_buildCompactCache) {
            if (Image::textureCacheFileSize(key) < largeFile || Image::hasTextureCacheFile(Image::compactCacheKey(key))) return;
        } else if (Image::hasTextureCacheFile(key)) {
            if (counted.insert(key).second) totalBytes += Image::textureCacheFileSize(key);
            return;
        }

        if (!cachingStateSet) {
            Unzip::setLoadingState(TranslationManager::getTranslation("ui.loading.caching"));
            cachingStateSet = true;
        }
        // Creating the image writes its cache file; it's released again right away.
        const auto image = Scratch::projectType == ProjectType::UNZIPPED
                               ? createImageFromFile(costume.fullName, true, halfQuality, 1.0f)
                               : createImageFromZip(costume.fullName, Unzip::zipArchive ? Unzip::zipArchive.get() : nullptr, halfQuality, 1.0f);
        if (!image.has_value()) NV2A_LOG("Precaching " + costume.fullName + " failed: " + image.error());
        if (!s_buildCompactCache && counted.insert(key).second) totalBytes += Image::textureCacheFileSize(key);
    };
    auto precacheAll = [&] {
        if (Scratch::stageSprite) {
            for (const auto &costume : Scratch::stageSprite->costumes)
                precacheCostume(costume);
        }
        for (auto *sprite : Scratch::sprites) {
            if (sprite == Scratch::stageSprite) continue;
            for (const auto &costume : sprite->costumes)
                precacheCostume(costume);
        }
    };

    precacheAll();
    // The images may not all fit uncompressed. Compressing them is slow, so that is done here and not while playing.
    const size_t textureMemory = OS::isEnhancedPlatform() ? 40 * 1024 * 1024 : 24 * 1024 * 1024;
    if (totalBytes > textureMemory) {
        s_buildCompactCache = true;
        precacheAll();
        s_buildCompactCache = false;
    }
    if (auto *r = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer())) {
        r->reclaimRetiredTextures();
    }
    malloc_trim(0);
}

nonstd::expected<void, std::string> Image_Xbox::refreshTexture() {
    releaseEffects();
    destroyTiles();

    if (!nv2aRenderer && Render::getGlobalRenderer()) {
        nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!nv2aRenderer) return nonstd::make_unexpected("No NV2A renderer");
    if (texture) {
        nv2aRenderer->destroyTexture(texture);
        texture = nullptr;
    }

    // An image from the cache has no CPU pixels left: decode the asset again.
    // loadTextureWithRetry also owns source decoding after reclamation.
    alphaMask.clear(); // describes the old pixels; getAlphaAt() reads the new ones
    alphaMaskPitch = 0;
    return loadTextureWithRetry();
}

Image_Xbox::Image_Xbox(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    maxTextureSize = {1024, 1024};
    nativeCache = true; // caches the encoded DXT/raw textures and the alpha mask
    cachedAssetPath = filePath;

    const auto initResult = initCached(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }
    const auto potentialError = loadTextureWithRetry();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_Xbox::Image_Xbox(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    nv2aRenderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    maxTextureSize = {1024, 1024};
    nativeCache = true; // caches the encoded DXT/raw textures and the alpha mask
    if (fromScratchProject) cachedAssetPath = filePath;

    const auto initResult = initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }
    const auto potentialError = loadTextureWithRetry();
    if (!potentialError.has_value()) error = potentialError.error();
}

Image_Xbox::~Image_Xbox() {
    releaseEffects();
    destroyTiles();
    if (texture && nv2aRenderer) {
        nv2aRenderer->destroyTexture(texture);
        texture = nullptr;
    }
}