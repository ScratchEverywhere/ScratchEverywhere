#include "window_cloud.hpp"
#include "input_cloud.hpp"
#include <input.hpp>
#include <platforms/cloud/cloud_session.hpp>
#include <platforms/os.hpp>

WindowCloud::WindowCloud(int width, int height, const std::string &title) {
    (void)width;
    (void)height;
    (void)title;
    Input::setGlobalInputDevice(new InputDevice_Cloud);
}

WindowCloud::~WindowCloud() = default;

void WindowCloud::cleanup() {}

bool WindowCloud::shouldClose() {
    return OS::toExit || Cloud::Session::get().shouldStop();
}

void WindowCloud::pollEvents() {}
void WindowCloud::swapBuffers() {}

void WindowCloud::resize(int width, int height) {
    (void)width;
    (void)height;
}

int WindowCloud::getWidth() const {
    return 0;
}

int WindowCloud::getHeight() const {
    return 0;
}

float WindowCloud::getPixelDensity() const {
    return 1.0f;
}

void *WindowCloud::getHandle() {
    return nullptr;
}
