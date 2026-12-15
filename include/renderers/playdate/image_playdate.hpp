#pragma once
#include "dither.hpp"
#include "nonstd/expected.hpp"
#include <image.hpp>
#include <playdate.hpp>
#include <se_export.hpp>

class SE_EXPORT Image_Playdate : public Image {
  public:
    Image_Playdate(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);

    Image_Playdate(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);

    ~Image_Playdate() override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;

    void *getNativeTexture() override;

    size_t gpuBytes() const override;

    nonstd::expected<void, std::string> refreshTexture() override;

  private:
    struct VariantKey {
        bool flip = false;
        int rotation = 0; // whole degrees
        int width = 0, height = 0;
        int baseWidth = 0; // width of the shrunk bitmap it was made from (0 = the original)
        bool operator==(const VariantKey &o) const { return flip == o.flip && rotation == o.rotation && width == o.width && height == o.height && baseWidth == o.baseWidth; }
    };
    struct Variant {
        bool used = false;
        VariantKey key;
        LCDBitmap *bitmap = nullptr;
        int width = 0, height = 0;
        uint32_t lastUsed = 0;
    };
    static constexpr int VariantCount = 3;
    static constexpr int RecentCount = 4;
    Variant variants[VariantCount];
    VariantKey recentKeys[RecentCount];
    int recentNext = 0;
    uint32_t variantClock = 0;
    Variant *variantFor(const VariantKey &key, LCDBitmap *source, float rotationDegrees, float xScale, float yScale);
    void clearVariants();

    bool loadFromCache(const std::string &name, bool fromProject, ZipArchive *zip, bool halfQuality, float scale);
    void saveToCache(const std::string &name, float scale);
    std::string cachePath(const std::string &name, bool halfQuality, float scale) const;
    PlaydateGfx::DitherSettings dither;
    bool cacheable = false;
    bool cacheHalfQuality = false;

    LCDBitmap *bitmap = nullptr;
    LCDBitmap *flippedBitmap = nullptr;

    LCDBitmap *shrunk = nullptr;
    LCDBitmap *shrunkFlipped = nullptr;
    int shrunkWidth = 0, shrunkHeight = 0;

    nonstd::expected<void, std::string> setInitialTexture();
    void freeBitmaps();
    LCDBitmap *getFlipped();
    LCDBitmap *getShrunk(int width, int height);
    LCDBitmap *getShrunkFlipped();
};
