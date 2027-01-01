#pragma once
#if defined(RENDERER_OPENGL_CORE) && !defined(RENDERER_OPENGL)
#include <glad/gl.h>
#endif

#include <se_export.hpp>
#include <window.hpp>

#define GL_INCLUDE_NONE
#include <GLFW/glfw3.h>

class SE_EXPORT WindowGLFW : public WindowSE {
  public:
    WindowGLFW(int width, int height, const std::string &title);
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

    GLFWwindow *window = nullptr;
    int width = 0;
    int height = 0;
    bool vsync = true;
    float pixelDensity = 1.0f;
};
