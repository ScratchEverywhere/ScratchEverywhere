#include "window_3ds.hpp"
#include "input_3ds.hpp"
#include <iostream>

Window3DS::Window3DS(int w, int h, const std::string &title) {
    Input::setGlobalInputDevice(new InputDevice_3DS);
    gfxInitDefault();

    C3D_Init(0x100000);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();
}

void Window3DS::cleanup() {
    C2D_Fini();
    C3D_Fini();
    gfxExit();
}

bool Window3DS::shouldClose() {
    return !aptMainLoop();
}

void Window3DS::pollEvents() {
    // do we even poll events on 3DS?
}

void Window3DS::swapBuffers() {
    // 3DS buffers are swapped by C3D_FrameEnd which is called in Render::renderSprites
}

void Window3DS::resize(int width, int height) {
    // 3DS screen size is fixed
}

int Window3DS::getWidth() const {
    return width;
}

int Window3DS::getHeight() const {
    return height;
}

float Window3DS::getPixelDensity() const {
    return 1.0f;
}

void *Window3DS::getHandle() {
    return nullptr;
}

void Window3DS::setVsync(bool enable) {
    vsync = enable;
}

bool Window3DS::getVsync() const {
    return vsync;
}