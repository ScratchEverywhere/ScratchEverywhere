#pragma once
#include <se_export.hpp>
#include <window.hpp>

class SE_EXPORT WindowCloud : public WindowSE {
  public:
    WindowCloud(int width, int height, const std::string &title);
    ~WindowCloud() override;

    void cleanup() override;

    bool shouldClose() override;
    void pollEvents() override;
    void swapBuffers() override;
    void resize(int width, int height) override;

    int getWidth() const override;
    int getHeight() const override;
    float getPixelDensity() const override;
    void *getHandle() override;
};
