#include "window_xbox.hpp"
#include "widescreen_signal.hpp"
#include "input_xbox.hpp"
#include "renderer_xbox.hpp"
#include <input.hpp>
#include <log.hpp>
#include <os.hpp>
#include <renderer.hpp>

#include <platforms/xbox/compat.hpp>

WindowXbox::WindowXbox(int width, int height, const std::string &title) {
    (void)title;
    Renderer_Xbox::initVideo();
    Renderer_Xbox::VideoDisplaySettings vds = Renderer_Xbox::getVideoDisplaySettings();

    this->width = vds.width > 0 ? vds.width : width;
    this->height = vds.height > 0 ? vds.height : height;
    this->pixelDensity = 1.0f;

    if (!XVideoSetMode(this->width, this->height, vds.bpp, REFRESH_DEFAULT)) {
        this->width = 640;
        this->height = 480;
        if (!XVideoSetMode(this->width, this->height, 32, REFRESH_DEFAULT)) {
            error = "Failed to set Xbox video mode";
            return;
        }
    }
    if (vds.isWidescreen) signalWidescreenToTV();
    VIDEO_MODE vm = XVideoGetMode();
    this->width = Renderer_Xbox::getLogicalWidth(vm.width, vm.height);
    this->height = vm.height;

    Input::setGlobalInputDevice(new InputDevice_Xbox);

    Log::log("WindowXbox initialized: " + std::to_string(this->width) + "x" + std::to_string(this->height) +
             " in a " + std::to_string(vm.width) + "x" + std::to_string(vm.height) + " video mode");
}

void WindowXbox::cleanup() {
    Input::destroyGlobalInputDevice();
}

bool WindowXbox::shouldClose() {
    return OS::toExit || shouldCloseFlag;
}

void WindowXbox::pollEvents() {
    xodk::input::usb::PollHubs();
}

void WindowXbox::swapBuffers() {
    if (Render::getGlobalRenderer()) {
        Render::endFrame();
    }
}

void WindowXbox::resize(int width, int height) {
    this->width = width;
    this->height = height;
    this->pixelDensity = 1.0f;
    Render::setRenderScale();
    Render::resizeSVGs();
}

int WindowXbox::getWidth() const {
    return width;
}

int WindowXbox::getHeight() const {
    return height;
}

float WindowXbox::getPixelDensity() const {
    return pixelDensity;
}

void *WindowXbox::getHandle() {
    return nullptr;
}

void WindowXbox::setVsync(bool enable) {}
bool WindowXbox::getVsync() const { return false; }