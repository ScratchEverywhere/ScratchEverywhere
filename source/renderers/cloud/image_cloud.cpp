#include "image_cloud.hpp"
#include "renderer_cloud.hpp"
#include <algorithm>
#include <log.hpp>
#include <math.hpp>
#include <platforms/cloud/cloud_assets.hpp>
#include <platforms/cloud/cloud_session.hpp>
#include <renderer.hpp>

namespace {

Renderer_Cloud *cloudRenderer() {
    return static_cast<Renderer_Cloud *>(Render::getGlobalRenderer());
}

nlohmann::json buildItem(const std::string &asset, double x, double y, double width, double height,
                         double rotationRadians, bool centered, float opacity, float brightness,
                         float colorEffect, bool flip, bool blend, const ImageSubrect *subrect,
                         int texWidth, int texHeight) {
    nlohmann::json item = {
        {"t", "img"},
        {"id", asset},
        {"x", x},
        {"y", y},
        {"w", width},
        {"h", height},
        {"rot", Math::radiansToDegrees(rotationRadians)},
        {"centered", centered},
        {"opacity", opacity},
        {"bright", brightness},
        {"color", colorEffect},
        {"flip", flip},
        {"blend", blend},
    };

    if (subrect != nullptr && texWidth > 0 && texHeight > 0) {
        item["uv"] = nlohmann::json::array({
            static_cast<double>(subrect->x) / texWidth,
            static_cast<double>(subrect->y) / texHeight,
            static_cast<double>(subrect->x + subrect->w) / texWidth,
            static_cast<double>(subrect->y + subrect->h) / texHeight,
        });
    }

    return item;
}

} // namespace

Image_Cloud::Image_Cloud(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    const auto initResult = init(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }
    const auto result = registerTexture();
    if (!result.has_value()) error = result.error();
}

Image_Cloud::Image_Cloud(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    const auto initResult = init(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }
    const auto result = registerTexture();
    if (!result.has_value()) error = result.error();
}

Image_Cloud::~Image_Cloud() = default;

nonstd::expected<void, std::string> Image_Cloud::registerTexture() {
    if (!asset.empty()) return {};

    if (imgData.pixels == nullptr || imgData.width <= 0 || imgData.height <= 0) {
        return nonstd::make_unexpected("image has no pixel data");
    }

    const std::vector<uint8_t> png = Cloud::encodePngRgba(imgData.pixels, imgData.width, imgData.height, imgData.pitch);
    if (png.empty()) return nonstd::make_unexpected("failed to encode PNG");

    const std::string id = Cloud::Session::get().registerTexture(png, imgData.width, imgData.height, reloadInfo.path);
    if (id.empty()) return nonstd::make_unexpected("failed to register texture asset");

    asset = id;

    // The PNG lives on disk now.
    // Keep only alpha for collision/pen sampling so large projects don't hold every costume's full RGBA copy in memory.
    discardColorData();
    return {};
}

nonstd::expected<void, std::string> Image_Cloud::refreshTexture() {
    asset.clear();
    return registerTexture();
}

void Image_Cloud::render(ImageRenderParams &params) {
    Renderer_Cloud *renderer = cloudRenderer();
    if (renderer == nullptr || !renderer->isBuildingScene()) return;
    if (asset.empty()) return;

    const float fullWidth = getExactWidth();
    const float fullHeight = getExactHeight();
    const float width = (params.subrect != nullptr ? static_cast<float>(params.subrect->w) / imgData.scale : fullWidth) * params.scale;
    const float height = (params.subrect != nullptr ? static_cast<float>(params.subrect->h) / imgData.scale : fullHeight) * params.scale;

    renderer->pushItem(buildItem(asset, params.x, params.y, width, height, params.rotation, params.centered,
                                 params.opacity, static_cast<float>(params.brightness), params.colorEffect,
                                 params.flip, params.blend, params.subrect, imgData.width, imgData.height));
}

void Image_Cloud::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    Renderer_Cloud *renderer = cloudRenderer();
    if (renderer == nullptr || !renderer->isBuildingScene()) return;
    if (asset.empty() || imgData.width <= 0 || imgData.height <= 0) return;

    const float destX = static_cast<float>(xPos) - (centered ? static_cast<float>(width) / 2.0f : 0.0f);
    const float destY = static_cast<float>(yPos) - (centered ? static_cast<float>(height) / 2.0f : 0.0f);

    const float srcPadding = std::max(1.0f, std::min(std::min(static_cast<float>(padding), imgData.width / 2.0f), static_cast<float>(imgData.height)) / 2.0f);
    const float srcCenterW = std::max(0.0f, imgData.width - 2.0f * srcPadding);
    const float srcCenterH = std::max(0.0f, imgData.height - 2.0f * srcPadding);

    const float dstCenterW = std::max(0.0f, static_cast<float>(width) - 2.0f * srcPadding);
    const float dstCenterH = std::max(0.0f, static_cast<float>(height) - 2.0f * srcPadding);

    struct Slice {
        float sx, sy, sw, sh;
        float dx, dy, dw, dh;
    };

    const Slice slices[] = {
        {0.0f, 0.0f, srcPadding, srcPadding, destX, destY, srcPadding, srcPadding},
        {srcPadding, 0.0f, srcCenterW, srcPadding, destX + srcPadding, destY, dstCenterW, srcPadding},
        {imgData.width - srcPadding, 0.0f, srcPadding, srcPadding, destX + srcPadding + dstCenterW, destY, srcPadding, srcPadding},
        {0.0f, srcPadding, srcPadding, srcCenterH, destX, destY + srcPadding, srcPadding, dstCenterH},
        {srcPadding, srcPadding, srcCenterW, srcCenterH, destX + srcPadding, destY + srcPadding, dstCenterW, dstCenterH},
        {imgData.width - srcPadding, srcPadding, srcPadding, srcCenterH, destX + srcPadding + dstCenterW, destY + srcPadding, srcPadding, dstCenterH},
        {0.0f, imgData.height - srcPadding, srcPadding, srcPadding, destX, destY + srcPadding + dstCenterH, srcPadding, srcPadding},
        {srcPadding, imgData.height - srcPadding, srcCenterW, srcPadding, destX + srcPadding, destY + srcPadding + dstCenterH, dstCenterW, srcPadding},
        {imgData.width - srcPadding, imgData.height - srcPadding, srcPadding, srcPadding, destX + srcPadding + dstCenterW, destY + srcPadding + dstCenterH, srcPadding, srcPadding},
    };

    for (const Slice &slice : slices) {
        if (slice.sw <= 0.0f || slice.sh <= 0.0f || slice.dw <= 0.0f || slice.dh <= 0.0f) continue;

        ImageSubrect subrect;
        subrect.x = static_cast<int>(slice.sx);
        subrect.y = static_cast<int>(slice.sy);
        subrect.w = static_cast<int>(slice.sw);
        subrect.h = static_cast<int>(slice.sh);

        const float centerX = slice.dx + slice.dw / 2.0f;
        const float centerY = slice.dy + slice.dh / 2.0f;

        renderer->pushItem(buildItem(asset, centerX, centerY, slice.dw, slice.dh, 0.0, true,
                                     1.0f, 0.0f, 0.0f, false, true, &subrect, imgData.width, imgData.height));
    }

    freeTimer = maxFreeTimer;
}

void *Image_Cloud::getNativeTexture() {
    return nullptr;
}
