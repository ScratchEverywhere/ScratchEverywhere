#pragma once
#include <3ds.h>
#include <citro2d.h>
#include <citro3d.h>
#include <se_export.hpp>
#include <window.hpp>

class SE_EXPORT Window3DS : public WindowSE {
  private:
    bool vsync = false;

  public:
    Window3DS(int width, int height, const std::string &title);
    void cleanup() override;

    bool shouldClose() override;
    void pollEvents() override;
    void swapBuffers() override;
    void resize(int width, int height) override;

    int getWidth() const override;
    int getHeight() const override;
    float getPixelDensity() const override;
    void *getHandle() override;

    virtual void setVsync(bool enable) override;
    virtual bool getVsync() const override;

    int width = 400;
    int height = 240;
};
