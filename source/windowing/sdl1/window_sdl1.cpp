#ifdef RENDERER_OPENGL
#include <renderers/opengl/renderer_gl.hpp>
#endif
#include "window_sdl1.hpp"
#if defined(_WIN32) || defined(_WIN64) || defined(__APPLE__)
#include <SDL_syswm.h>
#include <libdlgmod/libdlgmod.h>
#endif
#include "input_sdl1.hpp"
#include <chrono>
#include <cstdlib>
#include <input.hpp>
#include <log.hpp>
#include <math.hpp>
#include <optional>
#include <renderer.hpp>
#include <thread>
#ifdef RENDERER_SDL1
#include <renderers/sdl1/renderer_sdl1.hpp>
#endif

#ifdef PLATFORM_HAS_CONTROLLER
SDL_Joystick *controller = nullptr;
#endif

#ifdef RENDERER_OPENGL
static auto lastFrameTime = std::chrono::high_resolution_clock::now();
static const int TARGET_FPS = 60; // SDL1 OpenGL target frame rate for VSync-like behavior
#endif

#ifdef PLATFORM_HAS_KEYBOARD
static std::optional<TextKey> textKeyFromSDL(SDLKey sym) {
    switch (sym) {
    case SDLK_LEFT:
        return TextKey::Left;
    case SDLK_RIGHT:
        return TextKey::Right;
    case SDLK_UP:
        return TextKey::Up;
    case SDLK_DOWN:
        return TextKey::Down;
    case SDLK_HOME:
        return TextKey::Home;
    case SDLK_END:
        return TextKey::End;
    case SDLK_BACKSPACE:
        return TextKey::Backspace;
    case SDLK_DELETE:
        return TextKey::Delete;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return TextKey::Enter;
    case SDLK_ESCAPE:
        return TextKey::Escape;
    case SDLK_TAB:
        return TextKey::Tab;
    case SDLK_a:
        return TextKey::A;
    case SDLK_c:
        return TextKey::C;
    case SDLK_v:
        return TextKey::V;
    case SDLK_x:
        return TextKey::X;
    default:
        return std::nullopt;
    }
}
#endif

WindowSDL1::WindowSDL1(int width, int height, const std::string &title) {
    Input::setGlobalInputDevice(new InputDevice_SDL1);
#ifdef PLATFORM_HAS_KEYBOARD
    Input::textEventsNative = true;
#endif
#if defined(VITA)
    setenv("VITA_DISABLE_TOUCH_BACK", "1", 1);
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) < 0) {
        error = "Failed to initialize SDL1", true;
        return;
    }
    SDL_EnableUNICODE(1);
    SDL_WM_SetCaption(title.c_str(), NULL);

    if (Render::currentRenderer == Renderers::OpenGL) {
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

        window = SDL_SetVideoMode(width, height, 32, SDL_HWSURFACE | SDL_DOUBLEBUF | SDL_RESIZABLE | SDL_OPENGL);
    } else {
        window = SDL_SetVideoMode(width, height, 32, SDL_HWSURFACE | SDL_DOUBLEBUF | SDL_RESIZABLE);
    }

    if (!window) {
        error = "Failed to create SDL1 window", true;
        return;
    }

#ifdef PLATFORM_HAS_CONTROLLER
    if (SDL_NumJoysticks() > 0) controller = SDL_JoystickOpen(0);
#endif

    this->width = width;
    this->height = height;

    resize(width, height);

#if defined(_WIN32) || defined(_WIN64) || defined(__APPLE__)
    SDL_SysWMinfo system_info;
    SDL_VERSION(&system_info.version);
    SDL_GetWMInfo(&system_info);
#if defined(_WIN32) || defined(_WIN64)
    widget_set_owner(std::to_string((unsigned long long)(void *)system_info.info.win.window).c_str());
#elif defined(__APPLE__)
    widget_set_owner(std::to_string((unsigned long long)(void *)system_info.info.cocoa.window).c_str());
#endif
#endif

    // Print SDL version number. could be useful for debugging
    SDL_version ver;
    SDL_VERSION(&ver);
    Log::log("SDL v" + std::to_string(ver.major) + "." + std::to_string(ver.minor) + "." + std::to_string(ver.patch));
}

void WindowSDL1::cleanup() {
#ifdef PLATFORM_HAS_CONTROLLER
    if (controller) SDL_JoystickClose(controller);
#endif
    SDL_Quit();
}

bool WindowSDL1::shouldClose() {
    return shouldCloseFlag;
}

void WindowSDL1::pollEvents() {
    Input::mouseScrollDelta = 0;
    Input::mouseScrollPrecise = 0.0f;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_QUIT:
            OS::toExit = true;
            shouldCloseFlag = true;
            break;
        case SDL_VIDEORESIZE:
            resize(event.resize.w, event.resize.h);
            break;
#if defined(__PC__)
        case SDL_MOUSEBUTTONDOWN:
            if (event.button.button == SDL_BUTTON_WHEELUP) Input::mouseScrollDelta += 1, Input::mouseScrollPrecise += 1.0f;
            else if (event.button.button == SDL_BUTTON_WHEELDOWN) Input::mouseScrollDelta -= 1, Input::mouseScrollPrecise -= 1.0f;
            break;
#endif
#ifdef PLATFORM_HAS_KEYBOARD
        case SDL_KEYDOWN:
            if (!Input::isTextInputActive()) break;
            if (Input::textEditorActive) {
                const bool ctrl = (event.key.keysym.mod & KMOD_CTRL) != 0;
                const std::optional<TextKey> key = textKeyFromSDL(event.key.keysym.sym);
                const bool letter = key && (*key == TextKey::A || *key == TextKey::C || *key == TextKey::V || *key == TextKey::X);
                if (key && (!letter || ctrl)) {
                    Input::sendTextKey(*key, ((event.key.keysym.mod & KMOD_SHIFT) ? TextMod::Shift : 0) | (ctrl ? TextMod::Shortcut | TextMod::Word : 0));
                } else if (!ctrl) {
                    const Uint16 ch = event.key.keysym.unicode;
                    if (ch >= 32 && ch < 127) Input::sendTypedText(std::string(1, static_cast<char>(ch)));
                }
                break;
            }
            switch (event.key.keysym.sym) {
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_ESCAPE:
                Input::endTextInput();
                break;
            case SDLK_BACKSPACE:
                if (!Input::inputText.empty()) Input::inputText.pop_back();
                break;
            default: {
                const Uint16 ch = event.key.keysym.unicode;
                if (ch >= 32 && ch < 127) Input::inputText += static_cast<char>(ch);
            } break;
            }
            break;
#endif
        }
    }
}

void WindowSDL1::swapBuffers() {
#ifdef RENDERER_OPENGL
    if (Render::currentRenderer == Renderers::OpenGL) {
        SDL_GL_SwapBuffers();
        // Frame rate limiting for SDL1 OpenGL (VSync-like behavior)
        // SDL1 doesn't support SDL_GL_SetSwapInterval, so we manually limit frame rate
        auto now = std::chrono::high_resolution_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(now - lastFrameTime);
        auto frameTime = std::chrono::microseconds(1000000 / TARGET_FPS);

        if (elapsed < frameTime) {
            std::this_thread::sleep_for(frameTime - elapsed);
        }
        lastFrameTime = std::chrono::high_resolution_clock::now();
    }
#endif
}

void WindowSDL1::resize(int width, int height) {
    this->width = width;
    this->height = height;
    if (Render::currentRenderer == Renderers::OpenGL) {
        window = SDL_SetVideoMode(width, height, 32, SDL_HWSURFACE | SDL_DOUBLEBUF | SDL_RESIZABLE | SDL_OPENGL);
        if (window) {
#ifdef RENDERER_OPENGL
            glViewport(0, 0, width, height);
#endif
        }
    } else {
        window = SDL_SetVideoMode(width, height, 32, SDL_HWSURFACE | SDL_DOUBLEBUF | SDL_RESIZABLE);
    }
    Render::setRenderScale();
    Render::resizeSVGs();
}

int WindowSDL1::getWidth() const {
    return width;
}

int WindowSDL1::getHeight() const {
    return height;
}

int WindowSDL1::getScreenWidth() const {
    if (const SDL_VideoInfo *info = SDL_GetVideoInfo())
        if (info->current_w > 0) return info->current_w;
    return getWidth();
}

int WindowSDL1::getScreenHeight() const {
    if (const SDL_VideoInfo *info = SDL_GetVideoInfo())
        if (info->current_h > 0) return info->current_h;
    return getHeight();
}

void WindowSDL1::setTitle(const std::string &title) {
    SDL_WM_SetCaption(title.c_str(), nullptr);
}

float WindowSDL1::getPixelDensity() const {
    return 1.0f;
}

void *WindowSDL1::getHandle() {
    return window;
}

void WindowSDL1::setVsync(bool enable) {}
bool WindowSDL1::getVsync() const { return false; }

bool WindowSDL1::canOpenURL() const {
    return genericCanOpenURL();
}

bool WindowSDL1::openURL(const std::string &url) {
    return genericOpenURL(url);
}
