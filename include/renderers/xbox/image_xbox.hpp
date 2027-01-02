#pragma once
#include "nonstd/expected.hpp"
#include "renderer_xbox.hpp"
#include <image.hpp>
#include <se_export.hpp>
#include <string>
#include <vector>

#include <algorithm>
#include <cmath>

class SE_EXPORT Image_Xbox : public Image {
  public:
    struct Tile {
        NV2ATexture *texture = nullptr;
        int x = 0, y = 0, w = 0, h = 0;
    };

    struct EffectCacheStats {
        size_t bytes, peakBytes, entries;
        uint32_t created, evicted;
    };
    static EffectCacheStats getEffectCacheStats();

  private:
    std::vector<Tile> tiles;

    // One uploaded texture (or tile) as it goes into the texture cache: encoded `data`, or for 32-bit textures a
    // pointer into imgData.pixels.
    struct EncodedTile {
        int x = 0, y = 0, w = 0, h = 0;
        uint32_t codec = 0;
        std::vector<uint8_t> data;
        const uint8_t *rgba = nullptr;
        int rgbaPitch = 0;
    };

    bool compactUpload = false;
    nonstd::expected<void, std::string> loadTextureWithRetry();
    nonstd::expected<void, std::string> setInitialTexture();
    nonstd::expected<void, std::string> buildTiles();
    void destroyTiles();
    void storeInCache(bool tiled, const std::vector<EncodedTile> &encoded);
    // Uploads the cached payload in imgData.pixels. On failure, `corrupt` says whether the file is broken (and
    // should be deleted) or just can't be used right now (e.g. not enough memory for its format).
    nonstd::expected<void, std::string> uploadCachedPayload(bool &corrupt);
    std::string cacheVariant() const override;
    bool prefersCompactCache(int width, int height, size_t payloadBytes, uint8_t quality) const override;
    void storeCompactCache(const std::vector<uint8_t> &mask, const std::vector<EncodedTile> &encoded);

    void renderTiled(ImageRenderParams &params, bool gpuHue = false);
    void renderMosaic(ImageRenderParams &params, NV2ATexture *activeTex);
    void renderPixelate(ImageRenderParams &params, NV2ATexture *activeTex);
    void renderDeformedMesh(ImageRenderParams &params, NV2ATexture *activeTex,
                            bool hasWhirl, bool hasFisheye, bool hasMosaic);

    struct EffectHSVA {
        uint16_t h;
        uint8_t s, v, a;
    };

    // Looks effects (color/fisheye/whirl/pixelate/mosaic) are evaluated on the CPU into cached textures.
    struct EffectCacheSlot {
        NV2ATexture *texture = nullptr;
        float color = 0.0f;
        float fisheye = 0.0f;
        float whirl = 0.0f;
        float pixelate = 0.0f;
        float mosaic = 0.0f;
        uint32_t lastUsedFrame = 0;
        int effW = 0, effH = 0;

        bool matches(const ImageRenderParams &p) const {
            return std::abs(color - p.colorEffect) < 0.001f &&
                   std::abs(pixelate - p.pixelateEffect) < 0.001f;
        }
    };

    std::vector<EffectHSVA> hsvCache;
    int hsvW = 0, hsvH = 0;

    EffectCacheSlot effectSlots[2];
    std::vector<uint8_t> effectSource;
    const uint8_t *getEffectSource(int &pitch);
    NV2ATexture *acquireEffectTexture(const ImageRenderParams &params, bool residentOnly = false);
    void releaseEffects();

  public:
    NV2ATexture *texture = nullptr;
    Renderer_Xbox *nv2aRenderer = nullptr;

    Image_Xbox(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);
    Image_Xbox(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);
    ~Image_Xbox() override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;

    void *getNativeTexture() override;
    size_t gpuBytes() const override;

    std::string cachedAssetPath;

    static void precacheProjectTextures();

    nonstd::expected<void, std::string> refreshTexture() override;

    // Keep these members in every translation unit: SE_NV2A_PROFILE is
    // source-specific, while image.cpp also allocates Image_Xbox objects.
    // Guard diagnostic code, not object layout, to avoid undersized allocations.
    bool fxTraceInitialized = false;
    bool fxTraceWasActive = false;
    const NV2ATexture *fxTraceLastActiveTex = nullptr;
    NV2AScaleMode fxTraceLastScaleMode = NV2AScaleMode::PixelArt;
};
