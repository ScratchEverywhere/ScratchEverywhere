#pragma once
#include <se_export.hpp>

#include "nonstd/expected.hpp"
#include <SDL3/SDL.h>
#include <image.hpp>
#include <string>

class SE_EXPORT Image_SDL3 : public Image {
  private:
    nonstd::expected<void, std::string> setInitialTexture();

  public:
    SDL_Texture *texture = nullptr;
    SDL_Renderer *sdlRenderer = nullptr;

    Image_SDL3(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);

    Image_SDL3(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);

    ~Image_SDL3() override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;

    void *getNativeTexture() override;
    size_t gpuBytes() const override { return texture ? static_cast<size_t>(texture->w) * texture->h * SDL_BYTESPERPIXEL(texture->format) : 0; }

    nonstd::expected<void, std::string> refreshTexture() override;
    bool setSmooth(bool on) override;
};
