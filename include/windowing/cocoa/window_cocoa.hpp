#pragma once
#include <se_export.hpp>
#include <window.hpp>

class SE_EXPORT WindowCocoa : public WindowSE {
  public:
    WindowCocoa(int width, int height, const std::string &title);
    ~WindowCocoa() override;

    void cleanup() override;

    bool shouldClose() override;
    void pollEvents() override;
    void swapBuffers() override;
    void resize(int width, int height) override;

    int getWidth() const override;
    int getHeight() const override;
    float getPixelDensity() const override;
    void *getHandle() override;

    void *getMetalLayer();

    bool isVisible() const;

    void getMousePosition(int &x, int &y) const;

    void requestClose();
    void markResized();

  private:
    struct Impl;
    Impl *impl = nullptr;

    int width = 0;
    int height = 0;
    float pixelDensity = 1.0f;
    bool closeRequested = false;
    bool resizePending = false;
    bool cleanedUp = false;
};
