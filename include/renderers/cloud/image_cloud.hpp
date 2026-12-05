#pragma once
#include "nonstd/expected.hpp"
#include <image.hpp>
#include <se_export.hpp>
#include <string>

/**
 * Image backend for the cloud node. Pixels never reach a GPU: on construction
 * (and whenever an SVG is re-rasterized) the RGBA bitmap is PNG-encoded and
 * registered with the session asset store. Render calls append textured quads
 * to the scene currently being built by Renderer_Cloud.
 */
class SE_EXPORT Image_Cloud : public Image {
  public:
    Image_Cloud(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);
    Image_Cloud(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);
    ~Image_Cloud() override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;

    void *getNativeTexture() override;

    /// Content id assigned to this image's PNG in the session asset store.
    const std::string &assetId() const { return asset; }

  protected:
    nonstd::expected<void, std::string> refreshTexture() override;

  private:
    nonstd::expected<void, std::string> registerTexture();

    std::string asset;
};
