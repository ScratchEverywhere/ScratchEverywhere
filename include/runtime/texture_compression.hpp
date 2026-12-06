#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace se {

enum class LosslessCodec : uint8_t {
    None = 0,
    RleRgba32 = 1,
    LzByte = 2,
};

struct CompressedTextureBlob {
    LosslessCodec codec = LosslessCodec::None;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t pitch = 0;
    size_t rawBytes = 0;
    std::vector<uint8_t> payload;

    bool valid() const {
        return codec != LosslessCodec::None && width > 0 && height > 0 && rawBytes > 0 && !payload.empty();
    }

    size_t totalBytes() const {
        return sizeof(CompressedTextureBlob) + payload.size();
    }
};

struct CompressionMetrics {
    bool accepted = false;
    bool rejectedIncompressible = false;
    LosslessCodec chosenCodec = LosslessCodec::None;
    size_t rawBytes = 0;
    size_t compressedBytes = 0;
    size_t peakTempBytes = 0;
    uint64_t durationUs = 0;
};

struct DecompressionMetrics {
    bool ok = false;
    size_t restoredBytes = 0;
    uint64_t durationUs = 0;
};

/**
 * Losslessly compresses an RGBA32 pixel buffer using RleRgba32 and/or LzByte.
 * Rejects expansion or low-savings assets above `maxCompressedRatio` so
 * incompressible textures are not repeatedly recompressed.
 */
CompressionMetrics compressRgba32Lossless(const void *pixels,
                                          uint32_t width,
                                          uint32_t height,
                                          uint32_t pitch,
                                          double maxCompressedRatio,
                                          CompressedTextureBlob &outBlob);

/**
 * Restores exact RGBA32 bytes into `outPixels` (resized to `blob.pitch * blob.height`).
 */
DecompressionMetrics decompressRgba32Lossless(const CompressedTextureBlob &blob,
                                              std::vector<uint8_t> &outPixels);

} // namespace se
