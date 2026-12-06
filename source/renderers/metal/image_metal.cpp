#include "image_metal.hpp"

static constexpr unsigned int maxMetalTextureSize = 16384;

Image_Metal::Image_Metal(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {maxMetalTextureSize, maxMetalTextureSize};

    const auto result = init(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!result.has_value()) {
        error = result.error();
        return;
    }
}

Image_Metal::Image_Metal(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {maxMetalTextureSize, maxMetalTextureSize};

    const auto result = init(filePath, zip, bitmapHalfQuality, scale);
    if (!result.has_value()) {
        error = result.error();
        return;
    }
}

Image_Metal::~Image_Metal() = default;

void Image_Metal::render(ImageRenderParams &params) {
}

void Image_Metal::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
}

void *Image_Metal::getNativeTexture() {
    return nullptr;
}

nonstd::expected<void, std::string> Image_Metal::refreshTexture() {
    return {};
}
