#import <Cocoa/Cocoa.h>
#import <GameController/GameController.h>

#include "input_cocoa.hpp"
#include "window_cocoa.hpp"
#include <blockExecutor.hpp>
#include <gamepad_config.hpp>
#include <input_strings.hpp>
#include <renderer.hpp>

CocoaInputState &cocoaInputState() {
    static CocoaInputState state;
    return state;
}

InputDevice_Cocoa::InputDevice_Cocoa() {
    GamepadConfig::setBackendSupported(true);
}
InputDevice_Cocoa::~InputDevice_Cocoa() {}

std::array<int, 2> InputDevice_Cocoa::getTouchPosition() {
    std::array<int, 2> pos = {0, 0};

    Renderer *renderer = Render::getGlobalRenderer();
    if (renderer && renderer->window) {
        static_cast<WindowCocoa *>(renderer->window)->getMousePosition(pos[0], pos[1]);
    }

    Input::mousePointer.rawX = pos[0];
    Input::mousePointer.rawY = pos[1];

    Input::applyInputViewportOffset(pos[0], pos[1]);
    Input::scaleViewportToRenderSpace(pos[0], pos[1], Render::getWidth(), Render::getHeight());
    return pos;
}

static constexpr float kDeadzoneX = 10000.0f / 32767.0f;
static constexpr float kDeadzoneY = 18000.0f / 32767.0f;
static constexpr float kDeadzoneTrigger = 1000.0f / 32767.0f;

static GCExtendedGamepad *connectedGamepad() {
    for (GCController *controller in GCController.controllers) {
        if (controller.extendedGamepad) return controller.extendedGamepad;
    }
    return nil;
}

bool InputDevice_Cocoa::hasConnectedGamepad() {
    @autoreleasepool {
        return connectedGamepad() != nil;
    }
}

static void pollGamepad() {
    GCExtendedGamepad *pad = connectedGamepad();
    if (!pad) return;

    auto press = [](SCRATCH_KEY_INDEX key) {
        Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(key)]);
    };

    if (pad.dpad.up.isPressed) press(SCRATCH_KEY_INDEX::DPAD_UP);
    if (pad.dpad.down.isPressed) press(SCRATCH_KEY_INDEX::DPAD_DOWN);
    if (pad.dpad.left.isPressed) press(SCRATCH_KEY_INDEX::DPAD_LEFT);
    if (pad.dpad.right.isPressed) press(SCRATCH_KEY_INDEX::DPAD_RIGHT);

    if (pad.buttonA.isPressed) press(SCRATCH_KEY_INDEX::A);
    if (pad.buttonB.isPressed) press(SCRATCH_KEY_INDEX::B);
    if (pad.buttonX.isPressed) press(SCRATCH_KEY_INDEX::X);
    if (pad.buttonY.isPressed) press(SCRATCH_KEY_INDEX::Y);
    if (pad.leftShoulder.isPressed) press(SCRATCH_KEY_INDEX::SHOULDER_L);
    if (pad.rightShoulder.isPressed) press(SCRATCH_KEY_INDEX::SHOULDER_R);
    if (pad.buttonMenu.isPressed) press(SCRATCH_KEY_INDEX::START);

    if (@available(macOS 10.15, *)) {
        if (pad.buttonOptions && pad.buttonOptions.isPressed) press(SCRATCH_KEY_INDEX::BACK);
    }
    if (@available(macOS 10.14.1, *)) {
        if (pad.leftThumbstickButton && pad.leftThumbstickButton.isPressed) press(SCRATCH_KEY_INDEX::L_STICK_PRESSED);
        if (pad.rightThumbstickButton && pad.rightThumbstickButton.isPressed) press(SCRATCH_KEY_INDEX::R_STICK_PRESSED);
    }

    const float leftX = pad.leftThumbstick.xAxis.value;
    const float leftY = -pad.leftThumbstick.yAxis.value;
    const float rightX = pad.rightThumbstick.xAxis.value;
    const float rightY = -pad.rightThumbstick.yAxis.value;

    if (leftX > kDeadzoneX) press(SCRATCH_KEY_INDEX::L_STICK_RIGHT);
    if (leftX < -kDeadzoneX) press(SCRATCH_KEY_INDEX::L_STICK_LEFT);
    if (leftY > kDeadzoneY) press(SCRATCH_KEY_INDEX::L_STICK_DOWN);
    if (leftY < -kDeadzoneY) press(SCRATCH_KEY_INDEX::L_STICK_UP);
    if (rightX > kDeadzoneX) press(SCRATCH_KEY_INDEX::R_STICK_RIGHT);
    if (rightX < -kDeadzoneX) press(SCRATCH_KEY_INDEX::R_STICK_LEFT);
    if (rightY > kDeadzoneY) press(SCRATCH_KEY_INDEX::R_STICK_DOWN);
    if (rightY < -kDeadzoneY) press(SCRATCH_KEY_INDEX::R_STICK_UP);

    if (pad.leftTrigger.value > kDeadzoneTrigger) press(SCRATCH_KEY_INDEX::LEFT_TRIGGER);
    if (pad.rightTrigger.value > kDeadzoneTrigger) press(SCRATCH_KEY_INDEX::RIGHT_TRIGGER);

    Input::leftJoystick = {leftX, leftY};
    Input::rightJoystick = {rightX, rightY};
}

bool InputDevice_Cocoa::supportsSampling() const {
    return true;
}

void InputDevice_Cocoa::getInput() {
    Input::inputButtons.clear();
    Input::inputKeys.clear();
    Input::mousePointer.isPressed = false;
    Input::mousePointer.isMoving = false;

    CocoaInputState &state = cocoaInputState();

    for (const std::string &key : state.heldKeys) {
        Input::inputKeys.push_back(key);
    }
    @autoreleasepool {
        pollGamepad();
    }

    if (Input::sampling) GamepadConfig::sampleFromButtons();
    else GamepadConfig::updateFromButtons();

    if (!Input::inputKeys.empty()) Input::inputKeys.push_back("any");
    BlockExecutor::executeKeyHats();

    const std::array<int, 2> rawMouse = getTouchPosition();
    const auto coords = Scratch::screenToScratchCoords(rawMouse[0], rawMouse[1], Render::getWidth(), Render::getHeight());
    Input::mousePointer.x = coords.first;
    Input::mousePointer.y = coords.second;
    Input::clampMouseToStage();

    if (state.leftDown || state.rightDown || state.middleDown) Input::mousePointer.isPressed = true;

    if (state.rightDown) {
        Input::mousePointer.mouseButton = Input::Mouse::RIGHT;
    } else if (state.middleDown) {
        Input::mousePointer.mouseButton = Input::Mouse::MIDDLE;
    } else {
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
    }

    GamepadConfig::applyCursor();
    BlockExecutor::doSpriteClicking();
}

void InputDevice_Cocoa::setClipboardText(const std::string &text) {
    @autoreleasepool {
        NSString *string = [NSString stringWithUTF8String:text.c_str()];
        if (!string) return;
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        [pasteboard clearContents];
        [pasteboard setString:string forType:NSPasteboardTypeString];
    }
}

bool InputDevice_Cocoa::getClipboardText(std::string &out) {
    @autoreleasepool {
        NSString *string = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
        out = string ? string.UTF8String : "";
        return true;
    }
}

void InputDevice_Cocoa::startTextInput(const std::string &, bool) {
    cocoaInputState().textInputActive = true;
}

bool InputDevice_Cocoa::isTextInputActive() {
    return cocoaInputState().textInputActive;
}

void InputDevice_Cocoa::endTextInput() {
    cocoaInputState().textInputActive = false;
}
