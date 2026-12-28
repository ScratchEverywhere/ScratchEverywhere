#pragma once

#include <algorithm>
#include <cstddef>
#include "dxt_layout.hpp"

namespace XboxTextureBudget {

enum class Format { RGBA32, Raw16, DXT1, DXT5 };

struct Projection {
    size_t resident = 0;
    size_t peak = 0;
    size_t largestAllocation = 0;
};

// The source raster is already allocated when this is called. Only additional
// allocations are projected; physical allocations are rounded to kernel pages.
// `cachedInput` indicates the encoded texels/blocks are already resident in a
// cache payload buffer, so no temporary encoder buffers or cache copies are needed.
inline Projection project(int width, int height, Format format, bool tiled, bool cache, bool cachedInput = false) {
    Projection out;
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return out;
    const int side = tiled ? 256 : std::max(width, height);
    size_t encodedTotal = 0;
    size_t encodedLargest = 0;
    size_t swizzleScratch = 0;
    const bool isDxt = format == Format::DXT1 || format == Format::DXT5;
    for (int y = 0; y < height; y += side) {
        for (int x = 0; x < width; x += side) {
            const int w = std::min(side, width - x);
            const int h = std::min(side, height - y);
            size_t physical;
            size_t encoded = 0;
            if (isDxt) {
                const bool dxt5 = format == Format::DXT5;
                const auto layout = NV2ADxtLayout::make(w, h, dxt5);
                physical = size_t(layout.pitch) * (layout.height / 4);
                encoded = size_t((NV2ADxtLayout::powerOfTwo(w) + 3) / 4) *
                          ((NV2ADxtLayout::powerOfTwo(h) + 3) / 4) * (dxt5 ? 16 : 8);
            } else {
                const size_t bpp = format == Format::RGBA32 ? 4 : 2;
                const size_t rawBytes = size_t(NV2ADxtLayout::powerOfTwo(w)) * NV2ADxtLayout::powerOfTwo(h) * bpp;
                physical = rawBytes;
                swizzleScratch = std::max(swizzleScratch, rawBytes);
                if (format == Format::Raw16) encoded = size_t(w) * h * bpp;
            }
            physical = (physical + 4095) & ~size_t(4095);
            out.resident += physical;
            out.largestAllocation = std::max(out.largestAllocation, physical);
            if (!cachedInput) {
                encodedTotal += encoded;
                encodedLargest = std::max(encodedLargest, encoded);
                out.largestAllocation = std::max(out.largestAllocation, encoded);
            }
        }
    }
    // Raw swizzled uploads stage into a power-of-two buffer in updateTexture(),
    // and encoded tiles remain alive while a cache file is being assembled.
    const size_t workingEncoded = cachedInput ? 0 : (cache ? encodedTotal : encodedLargest);
    out.peak = out.resident + workingEncoded + swizzleScratch;
    return out;
}

inline bool fits(const Projection &projection, size_t available, size_t reserve) {
    return projection.resident != 0 && available > reserve && projection.peak <= available - reserve;
}

} // namespace XboxTextureBudget
