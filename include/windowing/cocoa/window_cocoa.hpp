#pragma once
#include <functional>
#include <se_export.hpp>
#include <window.hpp>

class SE_EXPORT WindowCocoa : public WindowSE {
  public:
    WindowCocoa(int width, int height, const std::string &title);
    ~WindowCocoa() override;

    void cleanup() override;

    bool shouldClose() override;
    void pollEvents() override;
    void waitForEvents(double seconds);
    void swapBuffers() override;
    void resize(int width, int height) override;

    int getWidth() const override;
    int getHeight() const override;
    float getPixelDensity() const override;
    float getRefreshRate() const override;
    void *getHandle() override;

    virtual void setVsync(bool enable) override;
    virtual bool getVsync() const override;

    bool canOpenURL() const override;
    bool openURL(const std::string &url) override;

    void *getMetalLayer();

    bool isVisible() const;

    void getMousePosition(int &x, int &y) const;

    void setLiveResizeHandler(std::function<void()> handler) { liveResizeHandler = std::move(handler); }
    void handleResizeNotification();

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
    bool inLiveResizeHandler = false;
    std::function<void()> liveResizeHandler;
    bool vsyncEnabled = true;

    void applyPendingResize();
};
