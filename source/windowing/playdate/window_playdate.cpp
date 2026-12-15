#include "window_playdate.hpp"
#include "input_playdate.hpp"
#include <playdate.hpp>

WindowPlaydate::WindowPlaydate(int width, int height, const std::string &title) {
    Input::setGlobalInputDevice(new InputDevice_Playdate);
}

void WindowPlaydate::cleanup() {}
bool WindowPlaydate::shouldClose() { return false; }
void WindowPlaydate::pollEvents() {}
void WindowPlaydate::swapBuffers() {}
void WindowPlaydate::resize(int width, int height) {}
int WindowPlaydate::getWidth() const { return Playdate::ScreenWidth; }
int WindowPlaydate::getHeight() const { return Playdate::ScreenHeight; }
float WindowPlaydate::getPixelDensity() const { return 1.0f; }
void *WindowPlaydate::getHandle() { return nullptr; }
void WindowPlaydate::setVsync(bool enable) {}
bool WindowPlaydate::getVsync() const { return true; }
