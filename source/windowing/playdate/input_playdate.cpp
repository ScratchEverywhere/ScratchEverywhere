#include "input_playdate.hpp"
#include <blockExecutor.hpp>
#include <gamepad_config.hpp>
#include <input.hpp>
#include <playdate.hpp>
#include <renderer.hpp>

InputDevice_Playdate::InputDevice_Playdate() {
    GamepadConfig::setBackendSupported(true);
}
InputDevice_Playdate::~InputDevice_Playdate() {}

std::array<int, 2> InputDevice_Playdate::getTouchPosition() {
    std::array<int, 2> pos = {0, 0};
    if (Input::mousePointer.isMoving) {
        pos[0] = static_cast<int>((Input::mousePointer.x * Render::renderScale) + (Render::getWidth() * 0.5f));
        pos[1] = static_cast<int>((-Input::mousePointer.y * Render::renderScale) + (Render::getHeight() * 0.5f));
    }
    return pos;
}

bool InputDevice_Playdate::hasConnectedGamepad() {
    return true;
}

bool InputDevice_Playdate::supportsSampling() const {
    return true;
}

void InputDevice_Playdate::getInput() {
    Input::inputButtons.clear();
    Input::inputKeys.clear();
    Input::mousePointer.isPressed = false;
    Input::mousePointer.isMoving = false;

    PDButtons held = static_cast<PDButtons>(0);
    se_pd->system->getButtonState(&held, nullptr, nullptr);

    if (held & kButtonUp) Input::buttonPress("dpadUp");
    if (held & kButtonDown) Input::buttonPress("dpadDown");
    if (held & kButtonLeft) Input::buttonPress("dpadLeft");
    if (held & kButtonRight) Input::buttonPress("dpadRight");
    if (held & kButtonA) Input::buttonPress("A");
    if (held & kButtonB) Input::buttonPress("B");

    constexpr float CrankDegreesPerClick = 50.0f;
    static float crankAccumulated = 0.0f;
    crankAccumulated += se_pd->system->getCrankChange();
    if (crankAccumulated >= CrankDegreesPerClick) {
        crankAccumulated -= CrankDegreesPerClick;
        Input::buttonPress("shoulderR");
    } else if (crankAccumulated <= -CrankDegreesPerClick) {
        crankAccumulated += CrankDegreesPerClick;
        Input::buttonPress("shoulderL");
    }

    GamepadConfig::State padState;
    padState.buttons[0] = (held & kButtonA) ? 1.0f : 0.0f;
    padState.buttons[1] = (held & kButtonB) ? 1.0f : 0.0f;
    padState.buttons[12] = (held & kButtonUp) ? 1.0f : 0.0f;
    padState.buttons[13] = (held & kButtonDown) ? 1.0f : 0.0f;
    padState.buttons[14] = (held & kButtonLeft) ? 1.0f : 0.0f;
    padState.buttons[15] = (held & kButtonRight) ? 1.0f : 0.0f;

    if (Input::sampling) {
        GamepadConfig::sample(padState);
    } else {
        if (!GamepadConfig::isActive()) GamepadConfig::updateDefaultCursor(padState);
        GamepadConfig::update(padState);
    }

    if (!Input::inputKeys.empty()) Input::inputKeys.push_back("any");
    BlockExecutor::executeKeyHats();

    GamepadConfig::applyCursor();
    BlockExecutor::doSpriteClicking();
}
