#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <image_xbox360.hpp>
#include <log.hpp>
#include <renderer.hpp>
#ifdef SE_SMART_TEXTURES
#include <runtime/texture_manager.hpp>
#endif
#include <stdexcept>
#include <vector>
Image_Xbox360::Image_Xbox360(const ImageData &data) {
    if (!data.pixels || data.format != IMAGE_FORMAT_RGBA32 || data.scale != 1 || data.width <= 0 || data.height <= 0 || int64_t(data.pitch) < int64_t(data.width) * 4 || data.width > XSDK_TEXTURE_MAX_SIZE || data.height > XSDK_TEXTURE_MAX_SIZE)
        throw std::invalid_argument("Invalid Xbox 360 raw costume");
    if (uint64_t(data.pitch) * uint64_t(data.height) > SIZE_MAX) throw std::overflow_error("Costume byte size overflow");
    imgData = data;
    imgData.pixels = nullptr;
    imgData.pixels = malloc(size_t(data.pitch) * data.height);
    if (!imgData.pixels) throw std::bad_alloc();
    memset(imgData.pixels, 0, size_t(data.pitch) * data.height);
    for (int row = 0; row < data.height; ++row)
        memcpy(static_cast<uint8_t *>(imgData.pixels) + size_t(row) * data.pitch, static_cast<const uint8_t *>(data.pixels) + size_t(row) * data.pitch, size_t(data.width) * 4);
    auto result = refreshTexture();
    if (!result) throw std::runtime_error(result.error());
}
nonstd::expected<void, std::string> Image_Xbox360::refreshTexture() {
    try {
#ifdef SE_SMART_TEXTURES
        const auto t0 = std::chrono::steady_clock::now();
#endif
        auto replacement = std::make_unique<TexturedQuadXbox360>(imgData, Render::getWidth(), Render::getHeight(), smoothScaling);
        texture_ = std::move(replacement);
#ifdef SE_SMART_TEXTURES
        if (!assetKey_.empty() && texture_) {
            const auto us = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
            const auto *ent = se::globalTextureManager().findAsset(assetKey_);
            const bool isRestore = (ent != nullptr && ent->evictCount > 0);
            se::globalTextureManager().recordGpuUpload(assetKey_, texture_->gpuTextureBytes(), us, 0, isRestore);
        }
#endif
        return {};
    } catch (const std::exception &failure) {
#ifdef SE_SMART_TEXTURES
        se::globalTextureManager().recordAllocationFailure();
#endif
        return nonstd::make_unexpected(std::string(failure.what()));
    }
}
void Image_Xbox360::render(ImageRenderParams &params) {
    if (params.opacity <= 0) return;
    if (!Render::getGlobalRenderer() || !Render::getGlobalRenderer()->hasFrameBegan)
        throw std::logic_error("Image render requires an open engine frame");
    if (!texture_ && !restoreGpuResource()) return;
#ifdef SE_SMART_TEXTURES
    if (!assetKey_.empty()) {
        se::globalTextureManager().setPinFlags(assetKey_, se::TEXTURE_PIN_IN_FLIGHT_GPU, true);
    }
#endif
    texture_->render(params, getWidth(), getHeight(), Render::getWidth(), Render::getHeight());
}
void Image_Xbox360::renderNineslice(double x, double y, double width, double height, double border, bool centered) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(border))
        throw std::invalid_argument("Non-finite nineslice geometry");
    if (width <= 0 || height <= 0) return;
    if (!Render::getGlobalRenderer() || !Render::getGlobalRenderer()->hasFrameBegan)
        throw std::logic_error("Nineslice render requires an open engine frame");
    if (!texture_ && !restoreGpuResource()) return;
    const double iw = getWidth(), ih = getHeight();
    if (iw <= 0 || ih <= 0) return;
    border = std::clamp(border, 0.0, std::min(iw, ih) / 2);
    const double bx = std::min(border, width / 2), by = std::min(border, height / 2);
    if (centered) {
        x -= width / 2;
        y -= height / 2;
    }
    const double dx[] = {0, bx, width - bx, width}, dy[] = {0, by, height - by, height};
    const double u[] = {0, border / iw, 1 - border / iw, 1}, v[] = {0, border / ih, 1 - border / ih, 1};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) {
            if (dx[col + 1] <= dx[col] || dy[row + 1] <= dy[row]) continue;
            ImageRenderParams p;
            p.x = x + dx[col];
            p.y = y + dy[row];
            p.centered = false;
            texture_->renderRegion(p, dx[col + 1] - dx[col], dy[row + 1] - dy[row], Render::getWidth(), Render::getHeight(), u[col], v[row], u[col + 1], v[row + 1]);
        }
}

namespace {
template <typename InitFn, typename RefreshFn>
void initXbox360Image(const std::string &path, ImageData &imgData, std::optional<std::string> &error, InitFn initFn, RefreshFn refreshFn) {
    try {
        // Shared PNG/SVG decoders produce RGBA bytes; the backend supplies the format tag.
        imgData.format = IMAGE_FORMAT_RGBA32;
#ifdef SE_SMART_TEXTURES
        const auto t0 = std::chrono::steady_clock::now();
#endif
        auto decoded = initFn();
        if (!decoded) {
            error = decoded.error();
            Log::logError("Xbox 360 image decode failed: " + path + ": " + *error);
            return;
        }
#ifdef SE_SMART_TEXTURES
        const auto us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
        se::globalTextureManager().recordDecode(
            path, uint32_t(imgData.width), uint32_t(imgData.height), imgData.scale,
            imgData.pixels ? size_t(imgData.height) * size_t(imgData.pitch) : 0, us);
#endif
        auto uploaded = refreshFn();
        if (!uploaded) error = uploaded.error();
        if (error) Log::logError("Xbox 360 image upload failed: " + path + ": " + *error);
    } catch (const std::exception &failure) {
        error = failure.what();
    }
}
} // namespace

// Use the engine's normal filesystem/archive resolution and bitmap/SVG decoding.
Image_Xbox360::Image_Xbox360(std::string path, bool fromProject, bool halfQuality, float scale)
    : assetKey_(path) {
    maxTextureSize = {XSDK_TEXTURE_MAX_SIZE, XSDK_TEXTURE_MAX_SIZE};
    initXbox360Image(path, imgData, error,
                     [&]() { return Image::init(path, fromProject, halfQuality, scale); },
                     [&]() { return refreshTexture(); });
}

Image_Xbox360::Image_Xbox360(std::string path, ZipArchive *zip, bool halfQuality, float scale)
    : assetKey_(path) {
    maxTextureSize = {XSDK_TEXTURE_MAX_SIZE, XSDK_TEXTURE_MAX_SIZE};
    initXbox360Image(path, imgData, error,
                     [&]() { return Image::init(path, zip, halfQuality, scale); },
                     [&]() { return refreshTexture(); });
}

Image_Xbox360::~Image_Xbox360() {
#ifdef SE_SMART_TEXTURES
    if (!assetKey_.empty()) {
        auto &mgr = se::globalTextureManager();
        if (texture_) mgr.recordGpuEviction(assetKey_);
        if (imgData.pixels) mgr.recordCpuEviction(assetKey_);
        mgr.eraseCompressedBacking(assetKey_);
    }
#endif
}

bool Image_Xbox360::ensureColorData() {
    if (imgData.pixels) return true;
#ifdef SE_SMART_TEXTURES
    std::vector<uint8_t> restored;
    if (!assetKey_.empty() && se::globalTextureManager().restoreAssetBacking(assetKey_, restored)) {
        imgData.pixels = malloc(restored.size());
        if (!imgData.pixels) return false;
        memcpy(imgData.pixels, restored.data(), restored.size());
        return true;
    }
#endif
    return Image::ensureColorData();
}

size_t Image_Xbox360::getGpuResidentBytes() const {
    return texture_ ? texture_->gpuTextureBytes() : 0;
}

bool Image_Xbox360::releaseGpuResource() {
#ifdef SE_SMART_TEXTURES
    if (!texture_ || !se::globalTextureManager().config().enableExperimentalXbox360) return false;
    texture_.reset();
    if (!assetKey_.empty()) se::globalTextureManager().recordGpuEviction(assetKey_);
    return true;
#else
    return false;
#endif
}

bool Image_Xbox360::restoreGpuResource() {
    if (texture_) return true;
#ifndef SE_SMART_TEXTURES
    return Image::ensureColorData() && refreshTexture().has_value();
#else
    const auto wall0 = std::chrono::steady_clock::now();
    se::RestorePathKind path = se::RestorePathKind::GpuFromCpuPixels;
    if (!imgData.pixels) {
        if (!assetKey_.empty() && se::globalTextureManager().hasCompressedBacking(assetKey_)) {
            path = se::RestorePathKind::CompressedBacking;
        } else {
            path = isSVGImage ? se::RestorePathKind::SvgReraster : se::RestorePathKind::SourceDecode;
        }
        if (!ensureColorData()) {
            const auto failUs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - wall0).count());
            se::globalTextureManager().recordRestoreEvent(assetKey_, path, false, failUs);
            return false;
        }
        if (path == se::RestorePathKind::SvgReraster || path == se::RestorePathKind::SourceDecode) {
            const auto decUs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - wall0).count());
            se::globalTextureManager().recordDecode(
                assetKey_, uint32_t(imgData.width), uint32_t(imgData.height), imgData.scale,
                imgData.pixels ? size_t(imgData.height) * size_t(imgData.pitch) : 0, decUs, true);
        }
    }
    const auto res = refreshTexture();
    const auto wallUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - wall0).count());
    se::globalTextureManager().recordRestoreEvent(assetKey_, path, res.has_value(), wallUs);
    return res.has_value();
#endif
}

bool Image_Xbox360::compressAndReleaseCpuPixels() {
#ifdef SE_SMART_TEXTURES
    const auto &cfg = se::globalTextureManager().config();
    if (!cfg.enableExperimentalXbox360 || !cfg.enableLosslessCompression || assetKey_.empty() || !imgData.pixels) {
        return false;
    }
    if (!se::globalTextureManager().compressAssetBacking(
            assetKey_, imgData.pixels, uint32_t(imgData.width), uint32_t(imgData.height), uint32_t(imgData.pitch))) {
        return false;
    }
    discardColorData();
    if (!imgData.pixels) {
        se::globalTextureManager().recordCpuEviction(assetKey_);
        return true;
    }
#endif
    return false;
}

bool Image_Xbox360::setSmooth(bool on) {
    smoothScaling = on;
    if (texture_) texture_->setSmooth(on);
    return true;
}
