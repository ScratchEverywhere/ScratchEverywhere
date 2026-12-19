#pragma once
#include "nonstd/expected.hpp"
#include <SDL.h>
#include <image.hpp>
#include <se_export.hpp>
#include <string>

class SE_EXPORT Image_SDL2 : public Image {
  private:
    nonstd::expected<void, std::string> setInitialTexture();

  public:
    SDL_Texture *texture = nullptr;
    SDL_Renderer *sdlRenderer = nullptr;

    Image_SDL2(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);

    Image_SDL2(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);

    ~Image_SDL2() override;

    void render(ImageRenderParams &params) override;
    void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) override;

    void *getNativeTexture() override;
    size_t gpuBytes() const override {
        if (!texture) return 0;
        Uint32 format = 0;
        int w = 0, h = 0;
        if (SDL_QueryTexture(texture, &format, nullptr, &w, &h) != 0) return 0;
#ifdef VITA
        w = (w + 7) & ~7; // gxm texture rows are padded to 8 pixels
#endif
        return static_cast<size_t>(w) * h * SDL_BYTESPERPIXEL(format);
    }

    nonstd::expected<void, std::string> refreshTexture() override;
    bool setSmooth(bool on) override;
};
