#pragma once
#include "nonstd/expected.hpp"
#include <gl2d.h>
#include <image.hpp>
#include <nds.h>
#include <se_export.hpp>
#include <unordered_map>

class SE_EXPORT Image_GL2D : public Image {
  private:
    nonstd::expected<void, std::string> setInitialTexture(bool fromScratchProject);
    void RGBAToPAL8();
    void *resizeRGBAImage(uint16_t newWidth, uint16_t newHeight);

    unsigned char *textureData = nullptr;
    unsigned short *paletteData = nullptr;
    int paletteSize = 0;
    int paletteID = -1;
    int resizedWidth = 0;
    int resizedHeight = 0;

  public:
    int textureID = -1;
    glImage texture = {};

    Image_GL2D(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);

    Image_GL2D(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);

    ~Image_GL2D() override;

    ImageData getPixels(ImageSubrect rect) override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;

    void *getNativeTexture() override;
    size_t gpuBytes() const override;

    nonstd::expected<void, std::string> refreshTexture() override;
};
