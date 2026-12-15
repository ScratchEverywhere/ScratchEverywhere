#pragma once
#include <SDL.h>
#include <se_export.hpp>
#include <window.hpp>

class SE_EXPORT WindowSDL2 : public WindowSE {
  public:
    WindowSDL2(int width, int height, const std::string &title);
    void cleanup() override;

    bool shouldClose() override;
    void pollEvents() override;
    void swapBuffers() override;
    void resize(int width, int height) override;

    int getWidth() const override;
    int getHeight() const override;
    int getScreenWidth() const override;
    int getScreenHeight() const override;
    void setTitle(const std::string &title) override;
    float getPixelDensity() const override;
    float getRefreshRate() const override;
    void *getHandle() override;

    virtual void setVsync(bool enable) override;
    virtual bool getVsync() const override;

    bool canOpenURL() const override;
    bool openURL(const std::string &url) override;

  private:
    void calculatePixelDensity();
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    int width = 0;
    int height = 0;
    float pixelDensity = 1.0f;
    bool shouldCloseFlag = false;
    bool vsync = false;
};
