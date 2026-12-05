#include "input_cloud.hpp"
#include <algorithm>
#include <blockExecutor.hpp>
#include <input.hpp>
#include <log.hpp>
#include <platforms/os.hpp>
#include <renderer.hpp>
#include <runtime.hpp>

namespace {
constexpr float stickX = 10000.0f / 32767.0f;
constexpr float stickY = 18000.0f / 32767.0f;
} // namespace

InputDevice_Cloud::InputDevice_Cloud() = default;
InputDevice_Cloud::~InputDevice_Cloud() = default;

std::array<int, 2> InputDevice_Cloud::getTouchPosition() {
    return {static_cast<int>(snapshot.mouseX), static_cast<int>(snapshot.mouseY)};
}

void InputDevice_Cloud::getInput() {
    Cloud::Session &session = Cloud::Session::get();
    session.applyControl();

    snapshot = session.takeInput();

    Input::inputButtons.clear();
    Input::inputKeys.clear();

    for (const auto &key : snapshot.keys) {
        if (!key.empty()) Input::inputKeys.push_back(key);
    }

    for (const auto &button : snapshot.buttons) {
        if (!button.empty()) Input::buttonPress(button);
    }

    const float lx = std::clamp(snapshot.joyLeftX, -1.0f, 1.0f);
    const float ly = std::clamp(snapshot.joyLeftY, -1.0f, 1.0f);
    const float rx = std::clamp(snapshot.joyRightX, -1.0f, 1.0f);
    const float ry = std::clamp(snapshot.joyRightY, -1.0f, 1.0f);
    if (lx > stickX) Input::buttonPress("LeftStickRight");
    if (lx < -stickX) Input::buttonPress("LeftStickLeft");
    if (ly > stickY) Input::buttonPress("LeftStickDown");
    if (ly < -stickY) Input::buttonPress("LeftStickUp");
    if (rx > stickX) Input::buttonPress("RightStickRight");
    if (rx < -stickX) Input::buttonPress("RightStickLeft");
    if (ry > stickY) Input::buttonPress("RightStickDown");
    if (ry < -stickY) Input::buttonPress("RightStickUp");

    Input::leftJoystick = {lx, ly};
    Input::rightJoystick = {rx, ry};

    const auto coords = Scratch::screenToScratchCoords(static_cast<float>(snapshot.mouseX), static_cast<float>(snapshot.mouseY),
                                                       Render::getWidth(), Render::getHeight());
    Input::mousePointer.x = coords.first;
    Input::mousePointer.y = coords.second;
    Input::clampMouseToStage();
    Input::mousePointer.isPressed = snapshot.mouseDown;
    if (snapshot.mouseButton == 2) {
        Input::mousePointer.mouseButton = Input::Mouse::RIGHT;
    } else if (snapshot.mouseButton == 1) {
        Input::mousePointer.mouseButton = Input::Mouse::MIDDLE;
    } else {
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
    }
    Input::mousePointer.isMoving = true;
    Input::mouseScrollDelta = snapshot.scroll;

    if (!Input::inputKeys.empty()) Input::inputKeys.push_back("any");

    BlockExecutor::executeKeyHats();
    BlockExecutor::doSpriteClicking();
}

std::string InputDevice_Cloud::openSoftwareKeyboard(const char *hintText) {
    return Cloud::Session::get().ask(hintText != nullptr ? hintText : "");
}

void InputDevice_Cloud::setClipboardText(const std::string &text) {
    // Clipboard writes are forwarded as a regular log event; the gateway can
    // decide whether the client should be allowed to receive it.
    Cloud::Session::get().send({{"type", "clipboard"}, {"text", text}});
}
