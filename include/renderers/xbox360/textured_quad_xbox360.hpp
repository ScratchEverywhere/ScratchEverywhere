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
    volatile uint32_t *vertices_ = nullptr;
    static constexpr uint32_t vertexSlots_ = 512;
    static constexpr uint32_t fenceBatchSize_ = 64;
    static constexpr uint32_t fenceBatchCount_ = vertexSlots_ / fenceBatchSize_;
    uint32_t vertexSlot_ = 0;
    int texWidth_ = 0, texHeight_ = 0;
    bool blendEnabled_ = true;
    float opacity_ = 1, brightness_ = 0, colorEffect_ = 0;
    float mosaicEffect_ = 0, pixelateEffect_ = 0, whirlEffect_ = 0, fisheyeEffect_ = 0;
    uint32_t batchFences_[fenceBatchCount_]{};
    bool batchUsed_[fenceBatchCount_]{};
    bool shadersAcquired_ = false;
    nonstd::expected<void, std::string> init(const ImageData &image, bool linear);
    void release();
    void render();

  public:
    size_t gpuBytes() const { return static_cast<size_t>(texWidth_) * texHeight_ * 4; }
    void setSmooth(bool linear);
    void renderRegion(const ImageRenderParams &params, float width, float height, int screenWidth, int screenHeight, float u0, float v0, float u1, float v1);
    TexturedQuadXbox360() = default;
    static nonstd::expected<std::unique_ptr<TexturedQuadXbox360>, std::string> create(const ImageData &image, bool linear = false);
    ~TexturedQuadXbox360();
    TexturedQuadXbox360(const TexturedQuadXbox360 &) = delete;
    TexturedQuadXbox360 &operator=(const TexturedQuadXbox360 &) = delete;
    void render(const ImageRenderParams &params, int imageWidth, int imageHeight, int screenWidth, int screenHeight);
    size_t gpuTextureBytes() const { return texWidth_ > 0 && texHeight_ > 0 ? size_t(texWidth_) * size_t(texHeight_) * 4 : 0; }
};
