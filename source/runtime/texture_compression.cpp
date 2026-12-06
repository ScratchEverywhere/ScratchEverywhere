#include "runtime/texture_compression.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace se {
namespace {

uint64_t steadyNowUs() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

// Encodes contiguous RGBA32 rows into 32-bit pixel runs and literal chunks.
// Packet header byte `h`:
//   bit 7 == 1 -> repeat pixel (count = (h & 0x7F) + 1), followed by 4 RGBA bytes
//   bit 7 == 0 -> literal pixels (count = (h & 0x7F) + 1), followed by count * 4 RGBA bytes
std::vector<uint8_t> encodeRleRgba32(const uint8_t *src, uint32_t width, uint32_t height, uint32_t pitch) {
    std::vector<uint8_t> out;
    const size_t rawRowBytes = static_cast<size_t>(width) * 4;
    out.reserve(std::min<size_t>(static_cast<size_t>(height) * rawRowBytes, 65536));

    auto loadPixel = [](const uint8_t *p) -> uint32_t {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    };

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y) * pitch;
        uint32_t x = 0;
        while (x < width) {
            const uint32_t cur = loadPixel(row + x * 4);
            uint32_t run = 1;
            while (x + run < width && run < 128 && loadPixel(row + (x + run) * 4) == cur) {
                ++run;
            }
            if (run >= 2) {
                out.push_back(static_cast<uint8_t>(0x80u | (run - 1u)));
                out.insert(out.end(), row + x * 4, row + x * 4 + 4);
                x += run;
                continue;
            }

            const uint32_t litStart = x;
            uint32_t litCount = 1;
            while (x + litCount < width && litCount < 128) {
                if (x + litCount + 1 < width &&
                    loadPixel(row + (x + litCount) * 4) == loadPixel(row + (x + litCount + 1) * 4)) {
                    break;
                }
                ++litCount;
            }
            out.push_back(static_cast<uint8_t>(litCount - 1u));
            out.insert(out.end(), row + litStart * 4, row + (litStart + litCount) * 4);
            x += litCount;
        }
    }
    return out;
}

bool decodeRleRgba32(const std::vector<uint8_t> &payload, uint32_t width, uint32_t height, uint32_t pitch, std::vector<uint8_t> &out) {
    out.assign(static_cast<size_t>(height) * pitch, 0);
    const size_t totalPixels = static_cast<size_t>(width) * height;
    size_t pixelIdx = 0;
    size_t pos = 0;

    while (pos < payload.size() && pixelIdx < totalPixels) {
        const uint8_t hdr = payload[pos++];
        const uint32_t count = static_cast<uint32_t>(hdr & 0x7Fu) + 1u;
        if (pixelIdx + count > totalPixels) return false;

        if (hdr & 0x80u) {
            if (pos + 4 > payload.size()) return false;
            const uint8_t px[4] = {payload[pos], payload[pos + 1], payload[pos + 2], payload[pos + 3]};
            pos += 4;
            for (uint32_t i = 0; i < count; ++i) {
                const size_t p = pixelIdx++;
                const size_t y = p / width;
                const size_t x = p % width;
                std::memcpy(out.data() + y * pitch + x * 4, px, 4);
            }
        } else {
            const size_t byteNeed = static_cast<size_t>(count) * 4;
            if (pos + byteNeed > payload.size()) return false;
            for (uint32_t i = 0; i < count; ++i) {
                const size_t p = pixelIdx++;
                const size_t y = p / width;
                const size_t x = p % width;
                std::memcpy(out.data() + y * pitch + x * 4, payload.data() + pos + static_cast<size_t>(i) * 4, 4);
            }
            pos += byteNeed;
        }
    }

    return pixelIdx == totalPixels && pos == payload.size();
}

// Fast bounded hash-table byte LZ77 codec over packed `width * 4` pixel stream.
// Tokens:
//   0xxxxxxx -> literal run of (x + 1) bytes (1..128)
//   1xxxxxxx -> match: len = (x & 0x7F) + 3 bytes (3..130), followed by uint16 LE distance (1..65535)
std::vector<uint8_t> encodeLzByte(const uint8_t *src, uint32_t width, uint32_t height, uint32_t pitch, size_t &tempBytesUsed) {
    const size_t rawSize = static_cast<size_t>(width) * height * 4;
    std::vector<uint8_t> linear;
    const uint8_t *in = src;
    if (pitch != width * 4) {
        linear.resize(rawSize);
        for (uint32_t y = 0; y < height; ++y) {
            std::memcpy(linear.data() + static_cast<size_t>(y) * width * 4, src + static_cast<size_t>(y) * pitch, static_cast<size_t>(width) * 4);
        }
        in = linear.data();
    }

    constexpr size_t kHashBits = 12;
    constexpr size_t kHashSize = 1u << kHashBits;
    std::vector<int32_t> head(kHashSize, -1);
    tempBytesUsed = linear.size() + kHashSize * sizeof(int32_t);

    auto hash4 = [](const uint8_t *p) -> size_t {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return (v * 2654435761u) >> (32 - kHashBits);
    };

    std::vector<uint8_t> out;
    out.reserve(rawSize / 2 + 16);

    size_t pos = 0;
    size_t anchor = 0;
    auto flushLiterals = [&](size_t end) {
        size_t cur = anchor;
        while (cur < end) {
            const size_t chunk = std::min<size_t>(128, end - cur);
            out.push_back(static_cast<uint8_t>(chunk - 1));
            out.insert(out.end(), in + cur, in + cur + chunk);
            cur += chunk;
        }
        anchor = end;
    };

    while (pos + 4 <= rawSize) {
        const size_t h = hash4(in + pos);
        const int32_t cand = head[h];
        head[h] = static_cast<int32_t>(pos);

        if (cand >= 0 && pos > static_cast<size_t>(cand) && (pos - static_cast<size_t>(cand)) <= 65535u) {
            const size_t dist = pos - static_cast<size_t>(cand);
            size_t matchLen = 0;
            const size_t maxMatch = std::min<size_t>(130, rawSize - pos);
            while (matchLen < maxMatch && in[static_cast<size_t>(cand) + matchLen] == in[pos + matchLen]) {
                ++matchLen;
            }
            if (matchLen >= 4) {
                flushLiterals(pos);
                out.push_back(static_cast<uint8_t>(0x80u | (matchLen - 3u)));
                out.push_back(static_cast<uint8_t>(dist & 0xFFu));
                out.push_back(static_cast<uint8_t>((dist >> 8) & 0xFFu));
                pos += matchLen;
                anchor = pos;
                continue;
            }
        }
        ++pos;
    }
    flushLiterals(rawSize);
    tempBytesUsed += out.capacity();
    return out;
}

bool decodeLzByte(const std::vector<uint8_t> &payload, uint32_t width, uint32_t height, uint32_t pitch, std::vector<uint8_t> &out) {
    const size_t rawSize = static_cast<size_t>(width) * height * 4;
    std::vector<uint8_t> linear;
    linear.reserve(rawSize);

    size_t pos = 0;
    while (pos < payload.size() && linear.size() < rawSize) {
        const uint8_t hdr = payload[pos++];
        if (hdr & 0x80u) {
            if (pos + 2 > payload.size()) return false;
            const size_t matchLen = static_cast<size_t>(hdr & 0x7Fu) + 3u;
            const size_t dist = static_cast<size_t>(payload[pos]) | (static_cast<size_t>(payload[pos + 1]) << 8);
            pos += 2;
            if (dist == 0 || dist > linear.size() || linear.size() + matchLen > rawSize) return false;
            for (size_t i = 0; i < matchLen; ++i) {
                linear.push_back(linear[linear.size() - dist]);
            }
        } else {
            const size_t litLen = static_cast<size_t>(hdr & 0x7Fu) + 1u;
            if (pos + litLen > payload.size() || linear.size() + litLen > rawSize) return false;
            linear.insert(linear.end(), payload.begin() + pos, payload.begin() + pos + litLen);
            pos += litLen;
        }
    }

    if (linear.size() != rawSize || pos != payload.size()) return false;
    out.assign(static_cast<size_t>(height) * pitch, 0);
    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(out.data() + static_cast<size_t>(y) * pitch,
                    linear.data() + static_cast<size_t>(y) * width * 4,
                    static_cast<size_t>(width) * 4);
    }
    return true;
}

} // namespace

CompressionMetrics compressRgba32Lossless(const void *pixels,
                                          uint32_t width,
                                          uint32_t height,
                                          uint32_t pitch,
                                          double maxCompressedRatio,
                                          CompressedTextureBlob &outBlob) {
    CompressionMetrics metrics{};
    outBlob = CompressedTextureBlob{};

    if (!pixels || width == 0 || height == 0 || pitch < width * 4) {
        return metrics;
    }

    const uint64_t t0 = steadyNowUs();
    const size_t rawBytes = static_cast<size_t>(width) * height * 4;
    metrics.rawBytes = rawBytes;

    const uint8_t *src = static_cast<const uint8_t *>(pixels);
    std::vector<uint8_t> rle = encodeRleRgba32(src, width, height, pitch);
    size_t peakTemp = rle.capacity();

    LosslessCodec bestCodec = LosslessCodec::RleRgba32;
    std::vector<uint8_t> bestPayload = std::move(rle);

    // If RLE didn't already cut by >50%, also try fast byte LZ77.
    if (bestPayload.size() * 2 > rawBytes) {
        size_t lzTemp = 0;
        std::vector<uint8_t> lz = encodeLzByte(src, width, height, pitch, lzTemp);
        peakTemp = std::max(peakTemp, lzTemp);
        if (lz.size() < bestPayload.size()) {
            bestCodec = LosslessCodec::LzByte;
            bestPayload = std::move(lz);
        }
    }

    metrics.peakTempBytes = peakTemp;
    metrics.compressedBytes = bestPayload.size();
    metrics.chosenCodec = bestCodec;

    const size_t maxAllowedBytes = static_cast<size_t>(static_cast<double>(rawBytes) * maxCompressedRatio);
    if (bestPayload.size() > maxAllowedBytes) {
        metrics.accepted = false;
        metrics.rejectedIncompressible = true;
        metrics.durationUs = steadyNowUs() - t0;
        return metrics;
    }

    outBlob.codec = bestCodec;
    outBlob.width = width;
    outBlob.height = height;
    outBlob.pitch = pitch;
    outBlob.rawBytes = rawBytes;
    outBlob.payload = std::move(bestPayload);

    metrics.accepted = true;
    metrics.durationUs = steadyNowUs() - t0;
    return metrics;
}

DecompressionMetrics decompressRgba32Lossless(const CompressedTextureBlob &blob,
                                              std::vector<uint8_t> &outPixels) {
    DecompressionMetrics metrics{};
    if (!blob.valid() || blob.pitch < blob.width * 4) return metrics;

    const uint64_t t0 = steadyNowUs();
    bool ok = false;
    if (blob.codec == LosslessCodec::RleRgba32) {
        ok = decodeRleRgba32(blob.payload, blob.width, blob.height, blob.pitch, outPixels);
    } else if (blob.codec == LosslessCodec::LzByte) {
        ok = decodeLzByte(blob.payload, blob.width, blob.height, blob.pitch, outPixels);
    }

    metrics.ok = ok;
    metrics.restoredBytes = ok ? static_cast<size_t>(blob.height) * blob.pitch : 0;
    metrics.durationUs = steadyNowUs() - t0;
    return metrics;
}

} // namespace se
