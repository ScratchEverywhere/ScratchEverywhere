#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <image_xbox360.hpp>
#include <log.hpp>
#include <renderer.hpp>
Image_Xbox360::Image_Xbox360(const ImageData &data) {
    if (!data.pixels || data.format != ImageFormat::RGBA8 || data.scale != 1 || data.width <= 0 || data.height <= 0 || int64_t(data.pitch) < int64_t(data.width) * 4 || data.width > XSDK_TEXTURE_MAX_SIZE || data.height > XSDK_TEXTURE_MAX_SIZE) {
        error = "Invalid Xbox 360 raw costume";
        return;
    }
    if (uint64_t(data.pitch) * uint64_t(data.height) > SIZE_MAX) {
        error = "Costume byte size overflow";
        return;
    }
    imgData = data;
    imgData.pixels = nullptr;
    imgData.pixels = malloc(size_t(data.pitch) * data.height);
    if (!imgData.pixels) {
        error = "Out of memory";
        return;
    }
    memset(imgData.pixels, 0, size_t(data.pitch) * data.height);
    for (int row = 0; row < data.height; ++row)
        memcpy(static_cast<uint8_t *>(imgData.pixels) + size_t(row) * data.pitch, static_cast<const uint8_t *>(data.pixels) + size_t(row) * data.pitch, size_t(data.width) * 4);
    auto result = refreshTexture();
    if (!result) error = result.error();
}
nonstd::expected<void, std::string> Image_Xbox360::refreshTexture() {
    auto replacement = TexturedQuadXbox360::create(imgData, smoothScaling);
    if (!replacement) return nonstd::make_unexpected(replacement.error());
    texture_ = std::move(*replacement);
    return {};
}
void Image_Xbox360::render(ImageRenderParams &params) {
    if (params.opacity <= 0) return;
    if (!Render::getGlobalRenderer() || !Render::getGlobalRenderer()->hasFrameBegan) {
        Log::logError("Image render requires an open engine frame");
        return;
    }
    if (!texture_ && !restoreGpuResource()) return;
    texture_->render(params, getWidth(), getHeight(), Render::getWidth(), Render::getHeight());
}
void Image_Xbox360::renderNineslice(double x, double y, double width, double height, double border, bool centered) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(border))
        return;
    if (width <= 0 || height <= 0) return;
    if (!Render::getGlobalRenderer() || !Render::getGlobalRenderer()->hasFrameBegan) {
        Log::logError("Nineslice render requires an open engine frame");
        return;
    }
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
    {
        // Shared PNG/SVG decoders produce RGBA bytes; the backend supplies the format tag.
        imgData.format = ImageFormat::RGBA8;
        auto decoded = initFn();
        if (!decoded) {
            error = decoded.error();
            Log::logError("Xbox 360 image decode failed: " + path + ": " + *error);
            return;
        }
        auto uploaded = refreshFn();
        if (!uploaded) error = uploaded.error();
        if (error) Log::logError("Xbox 360 image upload failed: " + path + ": " + *error);
    }
}
} // namespace

// Use the engine's normal filesystem/archive resolution and bitmap/SVG decoding.
Image_Xbox360::Image_Xbox360(std::string path, bool fromProject, bool halfQuality, float scale) {
    maxTextureSize = {XSDK_TEXTURE_MAX_SIZE, XSDK_TEXTURE_MAX_SIZE};
    initXbox360Image(path, imgData, error, [&]() { return Image::initCached(path, fromProject, halfQuality, scale); }, [&]() { return refreshTexture(); });
}

Image_Xbox360::Image_Xbox360(std::string path, ZipArchive *zip, bool halfQuality, float scale) {
    maxTextureSize = {XSDK_TEXTURE_MAX_SIZE, XSDK_TEXTURE_MAX_SIZE};
    initXbox360Image(path, imgData, error, [&]() { return Image::initCached(path, zip, halfQuality, scale); }, [&]() { return refreshTexture(); });
}

Image_Xbox360::~Image_Xbox360() = default;

bool Image_Xbox360::restoreGpuResource() {
    if (texture_) return true;
    return Image::ensureColorData() && refreshTexture().has_value();
}

bool Image_Xbox360::setSmooth(bool on) {
    smoothScaling = on;
    if (texture_) texture_->setSmooth(on);
    return true;
}
