#include "input_sdl2.hpp"
#include "log.hpp"
#include "window_sdl2.hpp"
#include <gamepad_config.hpp>
#ifdef __SWITCH__
#include <switch.h>
#endif
#ifdef __VFLASH__
#include <platforms/vflash/save_states.hpp>
#include <vflash/input.h>
#endif
#include <algorithm>
#include <blockExecutor.hpp>
#include <cctype>
#include <cstddef>
#include <input.hpp>
#include <map>
#include <renderer.hpp>
#include <string>
#include <touch_controls.hpp>
#include <types.hpp>
#ifdef __UBUNTUTOUCH__
#include <platforms/ut/swkbd_ut.hpp>
#endif
#include <utf8.hpp>
#include <vector>

#ifdef __WIIU__
#include <nn/act.h>
#endif

#ifdef __SWITCH__
extern char nickname[0x21];
#endif

#ifdef VITA
#include <psp2/apputil.h>
#include <psp2/system_param.h>
#endif

#ifdef WII
#include <ogc/conf.h>
#endif

#ifdef __PS4__
#include <orbis/UserService.h>
#endif

#ifdef __UBUNTUTOUCH__
bool utKeyboardShown = false;
UbuntuTouchKeyboard &getUbuntuTouchKeyboard() {
    static UbuntuTouchKeyboard instance;
    return instance;
}
#endif

#ifdef PLATFORM_HAS_CONTROLLER
extern SDL_GameController *controller;
#define CONTROLLER_DEADZONE_X Input::deadzoneX()
#define CONTROLLER_DEADZONE_Y Input::deadzoneY()
#define CONTROLLER_DEADZONE_TRIGGER 1000
#endif
#ifdef PLATFORM_HAS_TOUCH
extern bool touchActive;
extern SDL_Point touchPosition;
#endif

#ifdef ENABLE_CLOUDVARS
extern std::string cloudUsername;
extern bool cloudProject;
#endif

extern bool useCustomUsername;
extern std::string customUsername;

static constexpr SDL_GameControllerButton SDL2_GAMEPAD_KEYS[] = {
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_UP,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_DOWN,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_LEFT,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_A,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_B,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_X,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_Y,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_START,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_BACK,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_RIGHTSTICK,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_LEFTSTICK,
    SDL_CONTROLLER_BUTTON_INVALID,
    SDL_CONTROLLER_BUTTON_INVALID,
};

InputDevice_SDL2::InputDevice_SDL2() {
#ifdef PLATFORM_HAS_CONTROLLER
    GamepadConfig::setBackendSupported(true);
#endif
}
InputDevice_SDL2::~InputDevice_SDL2() {}

std::array<int, 2> InputDevice_SDL2::getTouchPosition() {
    std::array<int, 2> pos = {0, 0};
    int rawMouseX, rawMouseY;
#ifdef PLATFORM_HAS_TOUCH
    if (touchActive) {
        pos[0] = touchPosition.x;
        pos[1] = touchPosition.y;
        Input::mousePointer.rawX = pos[0];
        Input::mousePointer.rawY = pos[1];

    } else {
#endif
#ifdef PLATFORM_HAS_MOUSE
        SDL_GetMouseState(&rawMouseX, &rawMouseY);
        pos[0] = rawMouseX * Render::getPixelDensity();
        pos[1] = rawMouseY * Render::getPixelDensity();
#elif !defined(PLATFORM_HAS_TOUCH)
    if (Input::mousePointer.isMoving) {
        pos[0] = static_cast<int>((Input::mousePointer.x * Render::renderScale) + (Render::getWidth() * 0.5f));
        pos[1] = static_cast<int>((-Input::mousePointer.y * Render::renderScale) + (Render::getHeight() * 0.5f));
        return pos;
    }
#endif
#ifdef PLATFORM_HAS_TOUCH
    }
#endif

    Input::applyInputViewportOffset(pos[0], pos[1]);
    Input::scaleViewportToRenderSpace(pos[0], pos[1], Render::getWidth(), Render::getHeight());
    return pos;
}

std::vector<InputTouch> InputDevice_SDL2::getTouches() {
    std::vector<InputTouch> touches;
#ifdef PLATFORM_HAS_TOUCH
    const int renderWidth = Render::getWidth();
    const int renderHeight = Render::getHeight();
    const int numDevices = SDL_GetNumTouchDevices();

    for (int i = 0; i < numDevices; ++i) {
        const SDL_TouchID touchID = SDL_GetTouchDevice(i);
        const int numFingers = SDL_GetNumTouchFingers(touchID);

        for (int f = 0; f < numFingers; ++f) {
            const SDL_Finger *finger = SDL_GetTouchFinger(touchID, f);
            if (!finger) continue;

            int x = static_cast<int>(finger->x * renderWidth);
            int y = static_cast<int>(finger->y * renderHeight);

            Input::applyInputViewportOffset(x, y);
            Input::scaleViewportToRenderSpace(x, y, renderWidth, renderHeight);

            InputTouch touch;
            touch.x = x;
            touch.y = y;
            touches.push_back(touch);
        }
    }
#endif
    return touches;
}

bool InputDevice_SDL2::hasConnectedGamepad() {
#ifdef PLATFORM_HAS_CONTROLLER
    return controller != nullptr;
#else
    return false;
#endif
}

bool InputDevice_SDL2::supportsSampling() const {
    return true;
}

void InputDevice_SDL2::getInput() {
    Input::inputButtons.clear();
    Input::inputKeys.clear();
    Input::mousePointer.isPressed = false;

#ifdef PLATFORM_HAS_KEYBOARD

    const Uint8 *keyStates = SDL_GetKeyboardState(NULL);

    for (int sc = 0; sc < SDL_NUM_SCANCODES; ++sc) {
        if (!keyStates[sc]) continue;

        SDL_Scancode scancode = static_cast<SDL_Scancode>(sc);
        const char *rawName = SDL_GetScancodeName(scancode);

        std::string keyName = rawName ? rawName : "";
        std::transform(keyName.begin(), keyName.end(), keyName.begin(), ::tolower);

        if (keyName == "up") keyName = "up arrow";
        else if (keyName == "down") keyName = "down arrow";
        else if (keyName == "left") keyName = "left arrow";
        else if (keyName == "right") keyName = "right arrow";
#if defined(WEBOS)
        else if (keyName == "return") keyName = "a";
        else if (keyName == "stop") keyName = "b";
        else if (keyName == "pause") keyName = "1";
        else if (scancode == (SDL_Scancode)450) keyName = "0";
        else if (scancode == (SDL_Scancode)486) keyName = "l";
        else if (scancode == (SDL_Scancode)487) keyName = "x";
        else if (scancode == (SDL_Scancode)488) keyName = "y";
        else if (scancode == (SDL_Scancode)489) keyName = "r";
        else if (scancode == (SDL_Scancode)452) keyName = "z";
        else if (scancode == (SDL_Scancode)451) keyName = "f";
        // REMOTE SCANCODES
        // color dots: 486-489
        // forward: 451 | backward: 452
        // record: 453
        // play: 450
#else
        else if (keyName == "return") keyName = "enter";
#endif
        else if (keyName == "left shift" || keyName == "right shift") keyName = "shift";
        else if (keyName == "left ctrl" || keyName == "right ctrl") keyName = "control";
        else if (keyName == "pageup") keyName = "page up";
        else if (keyName == "pagedown") keyName = "page down";
        else if (keyName == "capslock") keyName = "caps lock";
        else if (keyName == "scrolllock") keyName = "scroll lock";

        Input::inputKeys.push_back(keyName);
    }
#endif

#ifdef __VFLASH__
    vflash_input_poll();
    const vflash_input_state_t *vf = vflash_input_get_state();
    if (vf && vf->connected) {
        const uint32_t buttons = VFlashSaveStates::filterButtons(vf->buttons);
        if (buttons & VFLASH_BTN_UP) Input::buttonPress("dpadUp");
        if (buttons & VFLASH_BTN_DOWN) Input::buttonPress("dpadDown");
        if (buttons & VFLASH_BTN_LEFT) Input::buttonPress("dpadLeft");
        if (buttons & VFLASH_BTN_RIGHT) Input::buttonPress("dpadRight");
        if (buttons & VFLASH_BTN_RED) Input::buttonPress("A");
        if (buttons & VFLASH_BTN_YELLOW) Input::buttonPress("B");
        if (buttons & VFLASH_BTN_GREEN) Input::buttonPress("X");
        if (buttons & VFLASH_BTN_BLUE) Input::buttonPress("Y");
        if (buttons & VFLASH_BTN_OK) {
            Input::buttonPress("start");
            Input::inputKeys.push_back("space");
        }
        if (buttons & VFLASH_BTN_EXIT) Input::buttonPress("back");
        if (buttons & VFLASH_BTN_STICK) Input::buttonPress("shoulderL");

        constexpr int16_t deadzone = 8192;
        if (vf->axis_x > deadzone) Input::buttonPress("LeftStickRight");
        else if (vf->axis_x < -deadzone) Input::buttonPress("LeftStickLeft");
        if (vf->axis_y > deadzone) Input::buttonPress("LeftStickDown");
        else if (vf->axis_y < -deadzone) Input::buttonPress("LeftStickUp");
    }
#elif defined(PLATFORM_HAS_CONTROLLER)

    const bool isWiimote = getControllerType() == ControllerType::Wiimote;
    const bool isNunchuck = getControllerType() == ControllerType::WiimoteNunchuk;

    auto dpad_handler = [&](SCRATCH_KEY_INDEX scratch_key) {
        if (SDL_GameControllerGetButton(controller, SDL2_GAMEPAD_KEYS[static_cast<int>(scratch_key)])) {
            Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(scratch_key)]);
        }
    };

    auto button_handler = [&](SCRATCH_KEY_INDEX scratch_key, SDL_GameControllerButton GCButton) {
        if (GCButton != SDL_CONTROLLER_BUTTON_INVALID) {
            if (SDL_GameControllerGetButton(controller, GCButton)) {
                Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(scratch_key)]);
            }

            return;
        }

        if (SDL_GameControllerGetButton(controller, SDL2_GAMEPAD_KEYS[static_cast<int>(scratch_key)])) {
            Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(scratch_key)]);
        }
    };

    dpad_handler(SCRATCH_KEY_INDEX::DPAD_UP);
    dpad_handler(SCRATCH_KEY_INDEX::DPAD_DOWN);
    dpad_handler(SCRATCH_KEY_INDEX::DPAD_LEFT);
    dpad_handler(SCRATCH_KEY_INDEX::DPAD_RIGHT);

    // Swap face buttons for Switch
#ifdef __SWITCH__
    button_handler(SCRATCH_KEY_INDEX::B, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_A);
    button_handler(SCRATCH_KEY_INDEX::A, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_B);
    button_handler(SCRATCH_KEY_INDEX::Y, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_X);
    button_handler(SCRATCH_KEY_INDEX::X, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_Y);
#else
    if (SDL_GameControllerGetButton(controller, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_A)) {
        Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::A)]);
#ifdef WII
        if (isNunchuck) Input::mousePointer.isPressed = true;
#endif
    }
    button_handler(SCRATCH_KEY_INDEX::B, SDL_CONTROLLER_BUTTON_INVALID);
    if (SDL_GameControllerGetButton(controller, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_X)) {
        Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::X)]);
#ifdef WII
        if (isWiimote) Input::mousePointer.isPressed = true;
#endif
    }
    button_handler(SCRATCH_KEY_INDEX::Y, SDL_CONTROLLER_BUTTON_INVALID);
#endif
    Input::mousePointer.isMoving = false;
    if (SDL_GameControllerGetButton(controller, SDL2_GAMEPAD_KEYS[static_cast<int>(SCRATCH_KEY_INDEX::SHOULDER_L)])) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::SHOULDER_L)]);
    if (SDL_GameControllerGetButton(controller, SDL2_GAMEPAD_KEYS[static_cast<int>(SCRATCH_KEY_INDEX::SHOULDER_R)])) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::SHOULDER_R)]);
    button_handler(SCRATCH_KEY_INDEX::START, SDL_CONTROLLER_BUTTON_INVALID);
    const bool sdlBack = SDL_GameControllerGetButton(controller, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_BACK);
    // fsr devkitpro binds the '-' button to "guide"... oookaaayyyyyy
    const bool wiimoteBack = SDL_GameControllerGetButton(controller, SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_GUIDE);

    if (((isWiimote || isNunchuck) && wiimoteBack) || ((!isWiimote && !isNunchuck) && sdlBack)) {
        Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::BACK)]);
    } else if ((isWiimote || isNunchuck) && sdlBack) {
        Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::SHOULDER_L)]);
    }
    button_handler(SCRATCH_KEY_INDEX::R_STICK_PRESSED, SDL_CONTROLLER_BUTTON_INVALID);
    button_handler(SCRATCH_KEY_INDEX::L_STICK_PRESSED, SDL_CONTROLLER_BUTTON_INVALID);
    float joyLeftX = SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_LEFTX);
    float joyLeftY = SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_LEFTY);
    if (joyLeftX > CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::L_STICK_RIGHT)]);
    if (joyLeftX < -CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::L_STICK_LEFT)]);
    if (joyLeftY > CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::L_STICK_DOWN)]);
    if (joyLeftY < -CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::L_STICK_UP)]);
    float joyRightX = SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_RIGHTX);
    float joyRightY = SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_RIGHTY);
    if (joyRightX > CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::R_STICK_RIGHT)]);
    if (joyRightX < -CONTROLLER_DEADZONE_X) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::R_STICK_LEFT)]);
    if (joyRightY > CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::R_STICK_DOWN)]);
    if (joyRightY < -CONTROLLER_DEADZONE_Y) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::R_STICK_UP)]);
    if (SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_TRIGGERLEFT) > CONTROLLER_DEADZONE_TRIGGER)
        Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::LEFT_TRIGGER)]);
    if (SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > CONTROLLER_DEADZONE_TRIGGER) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::RIGHT_TRIGGER)]);

#ifdef WII
    bool wii1 = false, wii2 = false;
    if (isNunchuck) {
        SDL_Joystick *joy = SDL_GameControllerGetJoystick(controller);
        // why is it 2 and 3 and not 1 and 2
        wii1 = SDL_JoystickGetButton(joy, 2);
        wii2 = SDL_JoystickGetButton(joy, 3);
        if (wii1) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::LEFT_TRIGGER)]);
        if (wii2) Input::buttonPress(CONTROLLER_STRINGS[static_cast<int>(SCRATCH_KEY_INDEX::RIGHT_TRIGGER)]);
    }
#endif

    GamepadConfig::State padState;
    {
        auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(controller, b) ? 1.0f : 0.0f; };
        auto axis = [&](SDL_GameControllerAxis a) { return std::clamp(SDL_GameControllerGetAxis(controller, a) / 32767.0f, -1.0f, 1.0f); };
        padState.buttons[0] = btn(SDL_CONTROLLER_BUTTON_A);
        padState.buttons[1] = btn(SDL_CONTROLLER_BUTTON_B);
        padState.buttons[2] = btn(SDL_CONTROLLER_BUTTON_X);
        padState.buttons[3] = btn(SDL_CONTROLLER_BUTTON_Y);
        padState.buttons[4] = btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
        padState.buttons[5] = btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
#ifdef WII
        if (wii1) padState.buttons[4] = 1.0f;
        if (wii2) padState.buttons[5] = 1.0f;
#endif
        padState.buttons[6] = std::max(0.0f, axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT));
        padState.buttons[7] = std::max(0.0f, axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT));
        padState.buttons[8] = ((isWiimote || isNunchuck) && wiimoteBack) || ((!isWiimote && !isNunchuck) && sdlBack) ? 1.0f : 0.0f;
        padState.buttons[9] = btn(SDL_CONTROLLER_BUTTON_START);
        padState.buttons[10] = btn(SDL_CONTROLLER_BUTTON_LEFTSTICK);
        padState.buttons[11] = btn(SDL_CONTROLLER_BUTTON_RIGHTSTICK);
        padState.buttons[12] = btn(SDL_CONTROLLER_BUTTON_DPAD_UP);
        padState.buttons[13] = btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
        padState.buttons[14] = btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
        padState.buttons[15] = btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
        padState.axes[0] = axis(SDL_CONTROLLER_AXIS_LEFTX);
        padState.axes[1] = axis(SDL_CONTROLLER_AXIS_LEFTY);
        padState.axes[2] = axis(SDL_CONTROLLER_AXIS_RIGHTX);
        padState.axes[3] = axis(SDL_CONTROLLER_AXIS_RIGHTY);
    }
    if (Input::sampling) {
        GamepadConfig::sample(padState);
    } else {
#if !defined(PLATFORM_HAS_MOUSE) && !defined(PLATFORM_HAS_TOUCH)
        if (!GamepadConfig::isActive()) GamepadConfig::updateDefaultCursor(padState);
#endif
        GamepadConfig::update(padState);
    }

    Input::leftJoystick.first = joyLeftX / 32767.0f;
    Input::leftJoystick.second = joyLeftY / 32767.0f;
    Input::rightJoystick.first = joyRightX / 32767.0f;
    Input::rightJoystick.second = joyRightY / 32767.0f;
#endif

    if (!Input::inputKeys.empty()) Input::inputKeys.push_back("any");
    BlockExecutor::executeKeyHats();

#ifdef PLATFORM_HAS_TOUCH
    if (touchActive) {
        // Transform touch coordinates to Scratch space
        int touchX = touchPosition.x, touchY = touchPosition.y;
        Input::mousePointer.rawX = touchX;
        Input::mousePointer.rawY = touchY;
        Input::applyInputViewportOffset(touchX, touchY);
        Input::scaleViewportToRenderSpace(touchX, touchY, Render::getWidth(), Render::getHeight());
        auto coords = Scratch::screenToScratchCoords(touchX, touchY, Render::getWidth(), Render::getHeight());
        Input::mousePointer.x = coords.first;
        Input::mousePointer.y = coords.second;
        Input::clampMouseToStage();
        // Touches on the on-screen controls drive game keys, not the stage.
        Input::mousePointer.isPressed = touchActive && !TouchControls::isPointOverControls(touchX, touchY);
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
        GamepadConfig::applyCursor();
        BlockExecutor::doSpriteClicking();
        return;
    }
#endif

#ifdef PLATFORM_HAS_MOUSE

    std::array<int, 2> rawMouse = getTouchPosition();
    Input::mousePointer.rawX = rawMouse[0];
    Input::mousePointer.rawY = rawMouse[1];

    auto coords = Scratch::screenToScratchCoords(rawMouse[0], rawMouse[1], Render::getWidth(), Render::getHeight());
    Input::mousePointer.x = coords.first;
    Input::mousePointer.y = coords.second;
    Input::clampMouseToStage();

    Uint32 buttons = SDL_GetMouseState(NULL, NULL);
    if (buttons & (SDL_BUTTON(SDL_BUTTON_LEFT) | SDL_BUTTON(SDL_BUTTON_RIGHT))) {
        Input::mousePointer.isPressed = true;
    }

    if (buttons & (SDL_BUTTON(SDL_BUTTON_RIGHT))) {
        Input::mousePointer.mouseButton = Input::Mouse::RIGHT;
    } else if (buttons & (SDL_BUTTON(SDL_BUTTON_MIDDLE))) {
        Input::mousePointer.mouseButton = Input::Mouse::MIDDLE;
    } else {
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
    }
#endif

    GamepadConfig::applyCursor();
    BlockExecutor::doSpriteClicking();
}

void InputDevice_SDL2::setClipboardText(const std::string &text) {
#if defined(__PC__)
    SDL_SetClipboardText(text.c_str());
#endif
}

bool InputDevice_SDL2::getClipboardText(std::string &out) {
#if defined(__PC__)
    if (!SDL_HasClipboardText()) {
        out.clear();
        return true;
    }
    if (char *clipboard = SDL_GetClipboardText()) {
        out = clipboard;
        SDL_free(clipboard);
        return true;
    }
#endif
    return false;
}

static bool sdlTextInputUsable() {
#if defined(SDL2_NO_TEXT_INPUT)
    return false;
#elif defined(PLATFORM_HAS_KEYBOARD) || defined(__UBUNTUTOUCH__)
    return true;
#else
    return SDL_HasScreenKeyboardSupport() == SDL_TRUE;
#endif
}

void InputDevice_SDL2::startTextInput(const std::string &hintText, bool numberKeyboard) {
    if (!sdlTextInputUsable()) {
        InputDevice::startTextInput(hintText, numberKeyboard);
        return;
    }
    SDL_StartTextInput();
#ifdef __UBUNTUTOUCH__
    getUbuntuTouchKeyboard().show();
    utKeyboardShown = true;
#endif
}

bool InputDevice_SDL2::isTextInputActive() {
#ifdef __UBUNTUTOUCH__
    if (utKeyboardShown) return true;
#endif
    if (sdlTextInputUsable() && SDL_IsTextInputActive() == SDL_TRUE) return true;
    return InputDevice::isTextInputActive();
}

void InputDevice_SDL2::endTextInput() {
#ifdef __UBUNTUTOUCH__
    if (utKeyboardShown) {
        getUbuntuTouchKeyboard().hide();
        utKeyboardShown = false;
    }
#endif
    if (sdlTextInputUsable() && SDL_IsTextInputActive() == SDL_TRUE) SDL_StopTextInput();
    if (InputDevice::isTextInputActive()) InputDevice::endTextInput();
}
