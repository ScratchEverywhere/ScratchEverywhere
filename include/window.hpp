#pragma once
#include <optional>
#include <se_export.hpp>
#include <string>
#include <types.hpp>

// 'Window' is a typedef in <X11/Xlib.h>: use 'WindowSE' as class name to avoid conflicts!

// note: this is in priority order, so keep that in mind.
// also make sure the order is the same between WindowingBackends and WindowingBackendNames
enum class SE_EXPORT WindowingBackends : uint8_t {
    Xbox,
    SDL3,
    SDL2,
    GLFW,
    N3DS,
    NDS,
    WiiU,
    SDL1,
    Win32,
    Cocoa,
    Libretro,
    Headless,
    Flatland,
    Xbox360,
    Playdate,
    _default,
};

constexpr std::array WindowingBackendNames = {
    "Xbox",
    "SDL3",
    "SDL2",
    "GLFW",
    "3DS",
    "NDS",
    "Wii U",
    "SDL1",
    "Windows Native",
    "macOS Native",
    "Libretro",
    "Headless",
    "Flatland",
    "Xbox 360",
    "Playdate"};

struct WindowingBackendInfo {
    uint8_t id;
    std::string name;
};

class SE_EXPORT WindowSE {
  public:
    virtual ~WindowSE() = default;
    static WindowingBackends currentWindowingBackend;
    static const std::vector<std::string> getAvailableWindowingBackends();

    static int msaaSamples;

    /**
     * Set if an error occurs in the constructor.
     */
    std::optional<std::string> error;

    virtual void cleanup() = 0;

    virtual bool shouldClose() = 0;
    virtual void pollEvents() = 0;
    virtual void swapBuffers() = 0;
    virtual void resize(int width, int height) = 0;

    virtual int getWidth() const = 0;
    virtual int getHeight() const = 0;
    virtual int getScreenWidth() const { return getWidth(); }
    virtual int getScreenHeight() const { return getHeight(); }
    virtual void setTitle(const std::string &) {}
    virtual float getPixelDensity() const = 0;
    virtual void *getHandle() = 0;
    virtual void setVsync(bool enable) = 0;
    virtual bool getVsync() const = 0;
    virtual float getRefreshRate() const { return 0.0f; }

    virtual bool canOpenURL() const { return false; }
    virtual bool openURL(const std::string &) { return false; }

    static bool genericCanOpenURL();
    static bool genericOpenURL(const std::string &url);
};

WindowSE *createWindow(int width, int height, const std::string &title, WindowingBackends backend = WindowingBackends::_default);
