#include "icon_snapshot.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <image.hpp>
#include <log.hpp>
#include <math.hpp>
#include <memory_monitor.hpp>
#include <renderer.hpp>
#include <runtime.hpp>
#include <vector>

namespace {

constexpr int OUT_WIDTH = 128;
constexpr int MAX_SAMPLES_PER_AXIS = 4;

struct Canvas {
    int width = 0, height = 0;
    float scale = 1.0f;
    std::vector<uint8_t> rgb;
    bool drewAnything = false;
};

struct PixelsGuard {
    Image *image;
    ImageData &data;
    bool ownedBuffer;
    bool restored;
    ~PixelsGuard() {
        if (ownedBuffer) std::free(data.pixels);
        if (restored) image->releaseColorData();
    }
};

void sample(const ImageData &data, float x, float y, float out[4]) {
    const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
    const float fx = x - x0, fy = y - y0;
    const auto texel = [&](int tx, int ty, float weight) {
        tx = std::clamp(tx, 0, data.width - 1);
        ty = std::clamp(ty, 0, data.height - 1);
        if (data.isCropped()) {
            tx -= data.crop.x;
            ty -= data.crop.y;
            if (tx < 0 || tx >= data.crop.w || ty < 0 || ty >= data.crop.h) return;
        }
        const uint8_t *p = static_cast<const uint8_t *>(data.pixels) + ty * data.pitch + tx * 4;
        const float a = p[3] / 255.0f;
        out[0] += p[0] * a * weight;
        out[1] += p[1] * a * weight;
        out[2] += p[2] * a * weight;
        out[3] += a * weight;
    };
    texel(x0, y0, (1 - fx) * (1 - fy));
    texel(x0 + 1, y0, fx * (1 - fy));
    texel(x0, y0 + 1, (1 - fx) * fy);
    texel(x0 + 1, y0 + 1, fx * fy);
}

void drawSprite(Canvas &canvas, Sprite *sprite) {
    if (!sprite->visible || sprite->currentCostume < 0 || static_cast<size_t>(sprite->currentCostume) >= sprite->costumes.size()) return;

    const Costume &costume = sprite->costumes[sprite->currentCostume];
    const auto found = Scratch::costumeImages.find(costume.fullName);
    if (found == Scratch::costumeImages.end()) return;
    Image *image = found->second.get();

    ImageData data = image->getPixels();
    const bool ownsBuffers = Render::currentRenderer == Renderers::Citro2D || Render::currentRenderer == Renderers::GL2D;
    bool restored = false;
    if (data.pixels && !ownsBuffers && data.pitch > 0 && data.pitch < data.storedWidth() * 4) {
        image->releaseColorData();
        data = image->getPixels();
    }
    if (!data.pixels) {
        if (ownsBuffers || !image->ensureColorData()) return;
        restored = true;
        data = image->getPixels();
    }
    const PixelsGuard guard{image, data, ownsBuffers, restored};
    if (!data.pixels || data.format != ImageFormat::RGBA8 || data.width <= 0 || data.height <= 0) return;

    const float imageW = image->getExactWidth(), imageH = image->getExactHeight();
    if (imageW <= 0.0f || imageH <= 0.0f) return;

    const int resolution = std::max(1, costume.bitmapResolution);
    float scale = static_cast<float>(sprite->size) * 0.01f / resolution;
    if (Scratch::bitmapHalfQuality && !costume.isSVG && resolution == 2) scale *= 2.0f;

    const float rotation = sprite->rotationStyle == Sprite::ALL_AROUND ? static_cast<float>(Math::degreesToRadians(sprite->rotation - 90)) : 0.0f;
    const bool flip = sprite->rotationStyle == Sprite::LEFT_RIGHT && sprite->rotation < 0;
    const float cosR = std::cos(rotation), sinR = std::sin(rotation);

    float offsetX = (imageW - static_cast<float>(costume.rotationCenterX) * 2.0f) * 0.5f;
    float offsetY = (imageH - static_cast<float>(costume.rotationCenterY) * 2.0f) * 0.5f;
    if (flip) offsetX = -offsetX;
    offsetX *= scale * sprite->stretchX * 0.01f;
    offsetY *= scale * sprite->stretchY * 0.01f;

    const float centerX = static_cast<float>(sprite->xPosition) + offsetX * cosR - offsetY * sinR;
    const float centerY = -static_cast<float>(sprite->yPosition) + offsetX * sinR + offsetY * cosR;

    const float scaleX = std::abs(sprite->stretchX) * 0.01f * scale, scaleY = std::abs(sprite->stretchY) * 0.01f * scale;
    if (scaleX <= 0.0f || scaleY <= 0.0f) return;
    const float opacity = 1.0f - std::clamp(sprite->ghostEffect, 0.0, 100.0) * 0.01f;

    const float halfW = imageW * scaleX * 0.5f, halfH = imageH * scaleY * 0.5f;
    const float extentX = std::abs(cosR) * halfW + std::abs(sinR) * halfH;
    const float extentY = std::abs(sinR) * halfW + std::abs(cosR) * halfH;
    const float stageW = static_cast<float>(Scratch::projectWidth), stageH = static_cast<float>(Scratch::projectHeight);

    const int x0 = std::max(0, static_cast<int>(std::floor((centerX - extentX + stageW * 0.5f) * canvas.scale)));
    const int x1 = std::min(canvas.width, static_cast<int>(std::ceil((centerX + extentX + stageW * 0.5f) * canvas.scale)));
    const int y0 = std::max(0, static_cast<int>(std::floor((centerY - extentY + stageH * 0.5f) * canvas.scale)));
    const int y1 = std::min(canvas.height, static_cast<int>(std::ceil((centerY + extentY + stageH * 0.5f) * canvas.scale)));

    const float texelsPerPixelX = (static_cast<float>(data.width) / imageW) / (scaleX * canvas.scale);
    const float texelsPerPixelY = (static_cast<float>(data.height) / imageH) / (scaleY * canvas.scale);
    const int samples = std::clamp(static_cast<int>(std::ceil(std::max(texelsPerPixelX, texelsPerPixelY))), 1, MAX_SAMPLES_PER_AXIS);

    const float texelX = static_cast<float>(data.width) / imageW, texelY = static_cast<float>(data.height) / imageH;

    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            float color[4] = {0, 0, 0, 0};
            for (int sj = 0; sj < samples; sj++) {
                for (int si = 0; si < samples; si++) {
                    const float dx = (x + (si + 0.5f) / samples) / canvas.scale - stageW * 0.5f - centerX;
                    const float dy = (y + (sj + 0.5f) / samples) / canvas.scale - stageH * 0.5f - centerY;
                    float u = (dx * cosR + dy * sinR) / scaleX;
                    const float v = (-dx * sinR + dy * cosR) / scaleY;
                    if (flip) u = -u;
                    if (u < -imageW * 0.5f || u >= imageW * 0.5f || v < -imageH * 0.5f || v >= imageH * 0.5f) continue;
                    sample(data, (u + imageW * 0.5f) * texelX - 0.5f, (v + imageH * 0.5f) * texelY - 0.5f, color);
                }
            }

            const float count = static_cast<float>(samples * samples);
            const float alpha = color[3] / count * opacity;
            if (alpha <= 0.0f) continue;

            uint8_t *dst = &canvas.rgb[(y * canvas.width + x) * 3];
            for (int c = 0; c < 3; c++)
                dst[c] = static_cast<uint8_t>(std::clamp(color[c] / count * opacity + dst[c] * (1.0f - alpha), 0.0f, 255.0f));
            canvas.drewAnything = true;
        }
    }
}

uint32_t crc32(const uint8_t *data, size_t size, uint32_t crc = 0) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < size; i++)
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

void put32(std::vector<uint8_t> &out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<uint8_t>(value >> shift));
}

void putChunk(std::vector<uint8_t> &out, const char type[4], const std::vector<uint8_t> &body) {
    put32(out, static_cast<uint32_t>(body.size()));
    std::vector<uint8_t> typed(type, type + 4);
    typed.insert(typed.end(), body.begin(), body.end());
    out.insert(out.end(), typed.begin(), typed.end());
    put32(out, crc32(typed.data(), typed.size()));
}

std::vector<uint8_t> encodePng(const Canvas &canvas) {
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(canvas.height) * (canvas.width * 3 + 1));
    for (int y = 0; y < canvas.height; y++) {
        raw.push_back(0);
        raw.insert(raw.end(), canvas.rgb.begin() + y * canvas.width * 3, canvas.rgb.begin() + (y + 1) * canvas.width * 3);
    }

    std::vector<uint8_t> zlib = {0x78, 0x01};
    for (size_t at = 0; at < raw.size(); at += 65535) {
        const size_t length = std::min<size_t>(65535, raw.size() - at);
        zlib.push_back(at + length >= raw.size() ? 1 : 0);
        zlib.push_back(length & 0xFF);
        zlib.push_back(length >> 8);
        zlib.push_back(~length & 0xFF);
        zlib.push_back((~length >> 8) & 0xFF);
        zlib.insert(zlib.end(), raw.begin() + at, raw.begin() + at + length);
    }
    uint32_t a = 1, b = 0;
    for (uint8_t byte : raw) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    put32(zlib, (b << 16) | a);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> header;
    put32(header, canvas.width);
    put32(header, canvas.height);
    header.insert(header.end(), {8, 2, 0, 0, 0});
    putChunk(png, "IHDR", header);
    putChunk(png, "IDAT", zlib);
    putChunk(png, "IEND", {});
    return png;
}

} // namespace

bool IconSnapshot::save(const std::string &pngPath) {
    if (Scratch::projectWidth <= 0 || Scratch::projectHeight <= 0) return false;

    struct QualityScope {
        uint8_t previous = Scratch::textureQuality;
        bool previousSmart = Scratch::smartQuality;
        QualityScope() {
            Scratch::textureQuality = 2;
            Scratch::smartQuality = false;
        }
        ~QualityScope() {
            Scratch::textureQuality = previous;
            Scratch::smartQuality = previousSmart;
        }
    } qualityScope;

    Canvas canvas;
    canvas.width = OUT_WIDTH;
    canvas.height = std::max(1, static_cast<int>(std::lround(static_cast<double>(OUT_WIDTH) * Scratch::projectHeight / Scratch::projectWidth)));
    canvas.scale = static_cast<float>(canvas.width) / static_cast<float>(Scratch::projectWidth);
    canvas.rgb.assign(static_cast<size_t>(canvas.width) * canvas.height * 3, 255);

    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        if (MemoryMonitor::refresh() != MemoryMonitor::Pressure::Ok) {
            Log::logWarning("Low memory while generating the project icon; saving the partial snapshot.");
            break;
        }
        drawSprite(canvas, *it);
    }
    if (!canvas.drewAnything) return false;

    const std::vector<uint8_t> png = encodePng(canvas);
    std::ofstream out(pngPath, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(out);
}
