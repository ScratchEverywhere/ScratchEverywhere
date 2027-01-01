#pragma once
#include <image.hpp>
#include <memory>
#include <nonstd/expected.hpp>
#include <string>
#include <xsdk/gpu.h>
#include <xsdk/shader.h>
#include <xsdk/texture.h>

// Native GPU resource consuming the engine byte-array image format.
class TexturedQuadXbox360 {
    XsdkTexture texture_{};
    XsdkSamplerState sampler_{};
    XsdkBlendState blend_{};
    XsdkBlendState blendOpaque_{};
    XsdkDepthStencilState depth_{};
    XsdkRasterState raster_{};
    int texWidth_ = 0, texHeight_ = 0;
    bool blendEnabled_ = true;
    float opacity_ = 1, brightness_ = 0, colorEffect_ = 0;
    float mosaicEffect_ = 0, pixelateEffect_ = 0, whirlEffect_ = 0, fisheyeEffect_ = 0;
    bool shadersAcquired_ = false;
    nonstd::expected<void, std::string> init(const ImageData &image, bool linear);
    void render(volatile uint32_t *vertices);

  public:
    /// Physical memory held by the texture; xsdk_gpu_alloc hands out whole 64 KB pages.
    size_t gpuBytes() const { return texture_.texels ? (static_cast<size_t>(texture_.size_bytes) + 0xFFFF) & ~static_cast<size_t>(0xFFFF) : 0; }
    /// Frees destroyed quads' textures once the GPU is done with them. With wait, blocks until all are freed.
    static void collectRetired(bool wait);
    void setSmooth(bool linear);
    void renderRegion(const ImageRenderParams &params, float width, float height, int screenWidth, int screenHeight, float u0, float v0, float u1, float v1);
    TexturedQuadXbox360() = default;
    static nonstd::expected<std::unique_ptr<TexturedQuadXbox360>, std::string> create(const ImageData &image, bool linear = false);
    ~TexturedQuadXbox360();
    TexturedQuadXbox360(const TexturedQuadXbox360 &) = delete;
    TexturedQuadXbox360 &operator=(const TexturedQuadXbox360 &) = delete;
    void render(const ImageRenderParams &params, int imageWidth, int imageHeight, int screenWidth, int screenHeight);
};
