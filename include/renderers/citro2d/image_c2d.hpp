#pragma once
#include "nonstd/expected.hpp"
#include <3ds.h>
#include <citro2d.h>
#include <citro3d.h>
#include <image.hpp>
#include <se_export.hpp>
#include <string>

class SE_EXPORT Image_C2D : public Image {
  private:
    nonstd::expected<void, std::string> setInitialTexture();
    const uint32_t rgbaToAgbr(uint32_t px);
    void renderSubrect(C2D_Image img, uint16_t srcX, uint16_t srcY, uint16_t srcW, uint16_t srcH, float destX, float destY, float destW, float destH, C2D_ImageTint *tint);

  public:
    C2D_Image texture{};

    Image_C2D(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);

    Image_C2D(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);

    ~Image_C2D() override;

    ImageData getPixels(ImageSubrect rect) override;

    void *getNativeTexture() override;
    size_t gpuBytes() const override { return texture.tex ? static_cast<size_t>(texture.tex->width) * texture.tex->height * 4 : 0; }

    nonstd::expected<void, std::string> refreshTexture() override;
    bool setSmooth(bool on) override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;
};
