#pragma once
#include "nonstd/expected.hpp"
#include <image.hpp>
#include <se_export.hpp>
#include <string>

namespace MTL {
class Texture;
}

class SE_EXPORT Image_Metal : public Image {
  private:
    MTL::Texture *texture = nullptr;
    bool premultiplied = false;

    bool setInitialTexture();

  public:
    Image_Metal(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);
    Image_Metal(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);
    ~Image_Metal() override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;

    void *getNativeTexture() override;
    size_t gpuBytes() const override;

    nonstd::expected<void, std::string> refreshTexture() override;
    bool setSmooth(bool on) override;
};
