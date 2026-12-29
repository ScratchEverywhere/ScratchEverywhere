#include "input_xbox.hpp"
#include <algorithm>
#include <blockExecutor.hpp>
#include <cstdint>
#include <cstring>
#include <gamepad_config.hpp>
#include <input.hpp>
#include <log.hpp>
#include <math.hpp>
#include <renderer.hpp>
#include <runtime.hpp>

#include <xodk/input/usb.hpp>
#include <xodk/input/xid.hpp>
static constexpr int CONTROLLER_DEADZONE_X=10000,CONTROLLER_DEADZONE_Y=18000,CONTROLLER_DEADZONE_TRIGGER=30;
static uint8_t s_padRawData[32]{};
static bool s_hasPadData=false;
static xodk::input::xid::Device *s_activePadDev=nullptr;
static void ensureUsbStack() { xodk::input::usb::Start();xodk::input::xid::RegisterDriver(); }

InputDevice_Xbox::InputDevice_Xbox() {
    Input::setControllerType(ControllerType::Xbox);
    GamepadConfig::setBackendSupported(true);
    ensureUsbStack();
}

InputDevice_Xbox::~InputDevice_Xbox() = default;

std::array<int, 2> InputDevice_Xbox::getTouchPosition() {
    std::array<int, 2> pos = {0, 0};
    if (Input::mousePointer.isMoving) {
        pos[0] = static_cast<int>((Input::mousePointer.x * Render::renderScale) + (Render::getWidth() * 0.5f));
        pos[1] = static_cast<int>((-Input::mousePointer.y * Render::renderScale) + (Render::getHeight() * 0.5f));
        return pos;
    }
    return pos;
}

void InputDevice_Xbox::getInput() {
    Input::inputButtons.clear();
    Input::inputKeys.clear();
    Input::mousePointer.isPressed = false;
    Input::mousePointer.isMoving = false;

    xodk::input::usb::PollHubs();
    s_activePadDev=xodk::input::xid::FirstDevice();
    while(s_activePadDev && xodk::input::xid::GetClass(s_activePadDev)!=xodk::input::xid::DeviceClass::GAME_CONTROLLER)
        s_activePadDev=xodk::input::xid::NextDevice(s_activePadDev);
    s_hasPadData=s_activePadDev && xodk::input::xid::PeekReport(s_activePadDev,s_padRawData,sizeof(s_padRawData))>=20;
    if (s_activePadDev && s_hasPadData) {
        uint8_t report[32];
        memcpy(report, s_padRawData, sizeof(report));

        // Check report length
        if (report[1] >= 14) {
            uint16_t dButtons = *reinterpret_cast<uint16_t *>(&report[2]);
            uint8_t btnA = report[4];
            uint8_t btnB = report[5];
            uint8_t btnX = report[6];
            uint8_t btnY = report[7];
            uint8_t btnBlack = report[8]; // shoulderR
            uint8_t btnWhite = report[9]; // shoulderL
            uint8_t triggerL = report[10];
            uint8_t triggerR = report[11];
            int16_t stickLX = *reinterpret_cast<int16_t *>(&report[12]);
            int16_t stickLY = *reinterpret_cast<int16_t *>(&report[14]);
            int16_t stickRX = *reinterpret_cast<int16_t *>(&report[16]);
            int16_t stickRY = *reinterpret_cast<int16_t *>(&report[18]);

            // D-Pad
            if (dButtons & (1 << 0)) {
                Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(DPAD_UP)]);
                if (btnWhite > 30) Input::mousePointer.y += 3;
            }
            if (dButtons & (1 << 1)) {
                Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(DPAD_DOWN)]);
                if (btnWhite > 30) Input::mousePointer.y -= 3;
            }
            if (dButtons & (1 << 2)) {
                Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(DPAD_LEFT)]);
                if (btnWhite > 30) Input::mousePointer.x -= 3;
            }
            if (dButtons & (1 << 3)) {
                Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(DPAD_RIGHT)]);
                if (btnWhite > 30) Input::mousePointer.x += 3;
            }

            // Start & Back
            if (dButtons & (1 << 4)) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(START)]);
            if (dButtons & (1 << 5)) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(BACK)]);

            // Thumb clicks
            if (dButtons & (1 << 6)) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(L_STICK_PRESSED)]);
            if (dButtons & (1 << 7)) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(R_STICK_PRESSED)]);

            // Face Buttons
            if (btnA > 30) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(A)]);
            if (btnB > 30) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(B)]);
            if (btnX > 30) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(X)]);
            if (btnY > 30) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(Y)]);

            // Shoulders
            if (btnWhite > 30) Input::buttonPress("shoulderL");
            if (btnBlack > 30) Input::buttonPress("shoulderR");

            // Analog Triggers
            if (triggerL > CONTROLLER_DEADZONE_TRIGGER) Input::buttonPress("LT");
            if (triggerR > CONTROLLER_DEADZONE_TRIGGER) Input::buttonPress("RT");

            // Left Thumbstick directions
            if (stickLX > CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(L_STICK_RIGHT)]);
            if (stickLX < -CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(L_STICK_LEFT)]);
            if (stickLY < -CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(L_STICK_DOWN)]);
            if (stickLY > CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(L_STICK_UP)]);

            // Right Thumbstick directions
            if (stickRX > CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(R_STICK_RIGHT)]);
            if (stickRX < -CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(R_STICK_LEFT)]);
            if (stickRY < -CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(R_STICK_DOWN)]);
            if (stickRY > CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[SKEY_ID(R_STICK_UP)]);

            // Normalized joystick values (-1.0f to 1.0f)
            Input::leftJoystick.first = static_cast<float>(stickLX) / 32767.0f;
            Input::leftJoystick.second = static_cast<float>(-stickLY) / 32767.0f; // invert Y for standard convention
            Input::rightJoystick.first = static_cast<float>(stickRX) / 32767.0f;
            Input::rightJoystick.second = static_cast<float>(-stickRY) / 32767.0f;
        }
    }

    GamepadConfig::updateFromButtons(true);

    if (!Input::inputKeys.empty()) {
        Input::inputKeys.push_back("any");
    }

    BlockExecutor::executeKeyHats();
    GamepadConfig::applyCursor();
    BlockExecutor::doSpriteClicking();
}

void InputDevice_Xbox::setClipboardText(const std::string &text) {
    (void)text;
}
