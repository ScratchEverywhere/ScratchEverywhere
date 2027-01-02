#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

/** Picks a texture quality for one image from the memory that is free right now, for the "Smart" quality setting. */
namespace SmartQuality {

enum Level : uint8_t {
    Low = 0,    // compressed, on renderers that can
    Medium = 1, // 16 bits per pixel
    High = 2,   // 32 bits per pixel
};

inline size_t textureBytes(int width, int height, Level level) {
    if (width <= 0 || height <= 0) return 0;
    const size_t bytesPerPixel = level == High ? 4 : level == Medium ? 2
                                                                     : 1;
    return static_cast<size_t>(width) * height * bytesPerPixel;
}

/** What an image of this size takes up at a level: its texture, and the CPU copy it is uploaded from */
inline size_t imageBytes(int width, int height, Level level) { return textureBytes(width, height, level) * 2; }

struct Pool {
    size_t availableBytes = 0;
    size_t totalBytes = 0; // 0 when the platform has no such pool
};

/** When MemoryMonitor calls memory low: a used ratio, or a number of free bytes when that is set */
struct LowMark {
    float ratio = 0.85f;
    size_t freeBytes = 0;
};

/** Free memory to leave alone, so that loading an image does not itself bring on a memory reclaim */
inline size_t reserveBytes(size_t totalBytes, const LowMark &mark) {
#ifdef __XBOX__
    // Enough to decode one more image of the largest size, 1024x1024.
    constexpr size_t maxReserve = 8 * 1024 * 1024;
#else
    constexpr size_t maxReserve = 64 * 1024 * 1024;
#endif
    const size_t low = mark.freeBytes ? mark.freeBytes : static_cast<size_t>(static_cast<double>(totalBytes) * (1.0 - mark.ratio));
    return std::min(low, maxReserve);
}

/**
 * The best level that still leaves the reserve free. High has to leave it twice over: many costumes load one after
 * another, and the first ones must not take everything at full quality.
 */
inline Level pick(int width, int height, const Pool &pool, const LowMark &mark, Level lowest) {
    const size_t reserve = reserveBytes(pool.totalBytes, mark);
    if (lowest >= High || pool.availableBytes >= imageBytes(width, height, High) + reserve * 2) return High;
    if (lowest >= Medium || pool.availableBytes >= imageBytes(width, height, Medium) + reserve) return Medium;
    return Low;
}

/** Same, when textures may also come out of a second pool. The fuller pool decides. */
inline Level pick(int width, int height, const Pool &main, const Pool &secondary, const LowMark &mark, Level lowest) {
    const Level level = pick(width, height, main, mark, lowest);
    return secondary.totalBytes ? std::min(level, pick(width, height, secondary, mark, lowest)) : level;
}

} // namespace SmartQuality
