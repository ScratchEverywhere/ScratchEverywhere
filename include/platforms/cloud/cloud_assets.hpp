#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Cloud {

/**
 * Encodes tightly packed RGBA pixels as a PNG. Returns an empty vector on
 * failure. Encoding is deterministic for identical input, which lets the
 * gateway treat asset ids as content addresses.
 */
std::vector<uint8_t> encodePngRgba(const void *pixels, int width, int height, int pitch);

/**
 * Encodes interleaved float samples in [-1, 1] as a 16-bit PCM WAV file.
 */
std::vector<uint8_t> encodeWavPcm16(const float *samples, size_t frames, int channels, int rate);

/**
 * Stable 64-bit content hash (FNV-1a) formatted as lowercase hex.
 */
std::string contentHash(const void *data, size_t size);

} // namespace Cloud
