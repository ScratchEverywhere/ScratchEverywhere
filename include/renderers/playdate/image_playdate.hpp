#pragma once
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
