#include <platforms/cloud/cloud_assets.hpp>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <miniz.h>

namespace Cloud {
namespace {

void put16(std::vector<uint8_t> &out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xff));
}

void put32(std::vector<uint8_t> &out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xff));
}

} // namespace

std::vector<uint8_t> encodePngRgba(const void *pixels, int width, int height, int pitch) {
    std::vector<uint8_t> out;
    if (pixels == nullptr || width <= 0 || height <= 0) return out;

    const size_t rowBytes = static_cast<size_t>(width) * 4;
    const auto *src = static_cast<const uint8_t *>(pixels);

    const void *input = pixels;
    std::vector<uint8_t> packed;
    if (pitch != static_cast<int>(rowBytes)) {
        if (pitch < static_cast<int>(rowBytes)) return out;
        packed.resize(rowBytes * static_cast<size_t>(height));
        for (int y = 0; y < height; ++y) {
            std::memcpy(packed.data() + static_cast<size_t>(y) * rowBytes,
                        src + static_cast<size_t>(y) * static_cast<size_t>(pitch),
                        rowBytes);
        }
        input = packed.data();
    }

    size_t length = 0;
    void *png = tdefl_write_image_to_png_file_in_memory_ex(input, width, height, 4, &length, 6, MZ_FALSE);
    if (png == nullptr) return out;

    out.assign(static_cast<uint8_t *>(png), static_cast<uint8_t *>(png) + length);
    mz_free(png);
    return out;
}

std::vector<uint8_t> encodeWavPcm16(const float *samples, size_t frames, int channels, int rate) {
    std::vector<uint8_t> out;
    if (samples == nullptr || frames == 0 || channels <= 0 || rate <= 0) return out;

    const uint32_t dataBytes = static_cast<uint32_t>(frames * static_cast<size_t>(channels) * sizeof(int16_t));
    const uint32_t byteRate = static_cast<uint32_t>(rate) * static_cast<uint32_t>(channels) * sizeof(int16_t);
    const uint16_t blockAlign = static_cast<uint16_t>(channels * sizeof(int16_t));

    out.reserve(44 + dataBytes);
    out.insert(out.end(), {'R', 'I', 'F', 'F'});
    put32(out, 36 + dataBytes);
    out.insert(out.end(), {'W', 'A', 'V', 'E'});
    out.insert(out.end(), {'f', 'm', 't', ' '});
    put32(out, 16);
    put16(out, 1); // PCM
    put16(out, static_cast<uint16_t>(channels));
    put32(out, static_cast<uint32_t>(rate));
    put32(out, byteRate);
    put16(out, blockAlign);
    put16(out, 16);
    out.insert(out.end(), {'d', 'a', 't', 'a'});
    put32(out, dataBytes);

    const size_t total = frames * static_cast<size_t>(channels);
    for (size_t i = 0; i < total; ++i) {
        const float clamped = std::clamp(samples[i], -1.0f, 1.0f);
        const int32_t scaled = static_cast<int32_t>(clamped * 32767.0f);
        put16(out, static_cast<uint16_t>(static_cast<int16_t>(scaled)));
    }
    return out;
}

std::string contentHash(const void *data, size_t size) {
    constexpr uint64_t offsetBasis = 1469598103934665603ULL;
    constexpr uint64_t prime = 1099511628211ULL;

    uint64_t hash = offsetBasis;
    const auto *bytes = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= prime;
    }

    char buffer[17];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(buffer);
}

} // namespace Cloud
