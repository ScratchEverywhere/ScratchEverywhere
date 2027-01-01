#include "input.hpp"
#include "gamepad_config.hpp"
#include "menuManager.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <keyboard.hpp>
#include <log.hpp>
#include <renderer.hpp>
#include <replay.hpp>
#include <settings.hpp>
#include <string>
#include <textInputMenu.hpp>
#include <timer.hpp>

InputDevice *globalInputDevice = nullptr;

std::pair<float, float> Input::leftJoystick = {0, 0};
std::pair<float, float> Input::rightJoystick = {0, 0};

std::vector<std::string> Input::inputButtons;
std::vector<std::string> Input::inputKeys;
std::map<std::string, std::string> Input::inputControls;
std::vector<std::string> Input::inputBuffer;
std::unordered_map<std::string, int> Input::keyHeldDuration;
const std::vector<std::string> *Input::keyEvents = nullptr;

bool Input::keyPressedOrRepeated(const std::string &key) {
    const auto held = keyHeldDuration.find(key);
    if (held == keyHeldDuration.end()) return false;
    if (held->second == 1) return true;
    const float framesPerRepeat = std::max(1.0f, Scratch::FPS / 30.0f);
    const float repeating = held->second - 15 * framesPerRepeat;
    return repeating > 0 && std::floor(repeating / framesPerRepeat) != std::floor((repeating - 1) / framesPerRepeat);
}

std::unordered_set<Block *> Input::codePressedBlockOpcodes;
Input::Mouse Input::mousePointer;
Sprite *Input::draggingSprite = nullptr;

static int controllerDeadzone = -1;

void Input::reloadControllerDeadzone() {
    int percent = 30;
    const auto j = SettingsManager::getConfigSettings();
    if (j.contains("ControllerDeadzone") && j["ControllerDeadzone"].is_string()) {
        const std::string text = j["ControllerDeadzone"].get<std::string>();
        char *end = nullptr;
        const long v = std::strtol(text.c_str(), &end, 10);
        if (end != text.c_str()) percent = static_cast<int>(std::clamp(v, 0L, 90L));
    }
    controllerDeadzone = percent;
}

int Input::controllerDeadzonePercent() {
    if (controllerDeadzone < 0) reloadControllerDeadzone();
    return controllerDeadzone;
}

int Input::deadzoneX() {
    return controllerDeadzonePercent() * 32767 / 100;
}

int Input::deadzoneY() {
    return std::min(32000, deadzoneX() * 9 / 5);
}
int Input::mouseScrollDelta = 0;
float Input::mouseScrollPrecise = 0.0f;

std::string Input::inputText = "";
bool Input::textAccepted = true;
static std::function<void(const std::string &)> pendingText;
std::vector<TextEvent> Input::textEvents;
bool Input::textEventsNative = false;
bool Input::textEditorActive = false;
static std::string appClipboard;

int Input::inputViewportX = 0;
int Input::inputViewportY = 0;
int Input::inputViewportW = 0;
int Input::inputViewportH = 0;

InputDevice *Input::getGlobalInputDevice() {
    return globalInputDevice;
}

void Input::setControllerType(ControllerType type) {
    if (globalInputDevice) globalInputDevice->setControllerType(type);
}

ControllerType Input::getControllerType() {
    if (globalInputDevice) return globalInputDevice->getControllerType();
    return ControllerType::Unknown;
}

void InputDevice::startTextInput(const std::string &hintText, bool numberKeyboard) { Keyboard::open(MenuManager::builder); }

bool InputDevice::isTextInputActive() { return Keyboard::isOpen(); };

void InputDevice::endTextInput() { Keyboard::close(MenuManager::builder); };

std::string InputDevice::openSoftwareKeyboard(const char *hintText) {
    MenuManager::unloadMenu(MenuId::TextInputMenu);
    MenuManager::loadedMenus[MenuId::TextInputMenu] = std::make_unique<TextInputMenu>(std::string(hintText));
    MenuManager::changeMenu(MenuId::TextInputMenu);
    TextInputMenu *menu = reinterpret_cast<TextInputMenu *>(MenuManager::loadedMenus[MenuId::TextInputMenu].get());

    while (Render::appShouldRun() && !menu->shouldEnd) {
        Input::getInput();
        Render::beginFrame(1, 0, 0, 0);
        MenuManager::render();
        Render::endFrame();
    }

    MenuManager::toUnload = MenuId::TextInputMenu;
    MenuManager::changeMenu(MenuManager::lastMenu);
    std::string ret = Input::inputText;
    Input::inputText.clear();
    return ret;
}

void Input::setGlobalInputDevice(InputDevice *device) {
    globalInputDevice = device;
}

void Input::destroyGlobalInputDevice() {
    if (globalInputDevice) delete globalInputDevice;
}

std::array<int, 2> Input::getTouchPosition() {
    std::array<int, 2> pos = {0, 0};
    if (globalInputDevice) pos = globalInputDevice->getTouchPosition();
#if !defined(PLATFORM_HAS_MOUSE) && !defined(PLATFORM_HAS_TOUCH)
    if (pos[0] == 0 && pos[1] == 0 && mousePointer.isMoving) {
        pos[0] = static_cast<int>((mousePointer.x * Render::renderScale) + (Render::getWidth() * 0.5f));
        pos[1] = static_cast<int>((-mousePointer.y * Render::renderScale) + (Render::getHeight() * 0.5f));
    }
#endif
    return pos;
}

std::vector<InputTouch> Input::getTouches() {
    std::vector<InputTouch> touches;
    if (globalInputDevice) touches = globalInputDevice->getTouches();

    if (touches.empty() && globalInputDevice) {
        const std::array<int, 2> pos = globalInputDevice->getTouchPosition();
        if (pos[0] != 0 || pos[1] != 0) {
            InputTouch touch;
            touch.x = pos[0];
            touch.y = pos[1];
            touches.push_back(touch);
        }
    }

    return touches;
}

bool Input::hasConnectedGamepad() {
#if defined(__3DS__) || defined(__WIIU__) || defined(VITA) || defined(__NDS__) // touch platforms with built-in physical controls
    return true;
#else
    if (globalInputDevice) return globalInputDevice->hasConnectedGamepad();
    return false;
#endif
}

void Input::applyShiftedKeys() {
    static constexpr std::pair<char, char> shifted[] = {
        {'1', '!'}, {'2', '@'}, {'3', '#'}, {'4', '$'}, {'5', '%'}, {'6', '^'}, {'7', '&'}, {'8', '*'}, {'9', '('}, {'0', ')'}, {'-', '_'}, {'=', '+'}, {'[', '{'}, {']', '}'}, {'\\', '|'}, {';', ':'}, {'\'', '"'}, {',', '<'}, {'.', '>'}, {'/', '?'}, {'`', '~'}};

    if (std::find(Input::inputKeys.begin(), Input::inputKeys.end(), "shift") == Input::inputKeys.end()) return;
    for (std::string &key : Input::inputKeys) {
        if (key.size() != 1) continue;
        for (const auto &[base, symbol] : shifted) {
            if (key[0] == base) {
                key[0] = symbol;
                break;
            }
        }
    }
}

void Input::requestText(const std::string &hintText, std::function<void(const std::string &)> done, const std::string &initialText) {
#ifdef __PLAYDATE__
    if (pendingText) return;
    inputText = initialText;
    pendingText = std::move(done);
    startTextInput(hintText);
    if (!isTextInputActive()) {
        auto callback = std::move(pendingText);
        pendingText = nullptr;
        inputText.clear();
        callback("");
    }
#else
    (void)initialText;
    done(openSoftwareKeyboard(hintText.c_str()));
#endif
}

void Input::pollText() {
    if (!pendingText || isTextInputActive()) return;
    auto callback = std::move(pendingText);
    pendingText = nullptr;
    const std::string text = textAccepted ? inputText : std::string();
    inputText.clear();
    callback(text);
}

void Input::getInput() {
    if (globalInputDevice) globalInputDevice->getInput();
    pollText();
    Input::applyShiftedKeys();
}

bool Input::sampling = false;

namespace {
std::vector<std::string> latchedKeys;
struct {
    bool pressed = false;
    int x = 0;
    int y = 0;
    decltype(Input::Mouse::mouseButton) button = Input::Mouse::LEFT;
} latchedMouse;
Timer sampleClock(true, true);
} // namespace

void Input::sample() {
    if (!globalInputDevice || !globalInputDevice->supportsSampling()) return;
    if (!sampleClock.hasElapsed(4)) return;
    sampleClock.start();

    const std::vector<std::string> keys = inputKeys;
    const std::vector<std::string> buttons = inputButtons;
    const Mouse mouse = mousePointer;
    const auto left = leftJoystick;
    const auto right = rightJoystick;

    sampling = true;
    globalInputDevice->getInput();
    sampling = false;

    inputKeys = keys;
    inputButtons = buttons;
    mousePointer = mouse;
    leftJoystick = left;
    rightJoystick = right;
}

void Input::latchKeys() {
    for (const std::string &key : inputKeys) {
        if (key == "any") continue;
        if (std::find(latchedKeys.begin(), latchedKeys.end(), key) == latchedKeys.end()) latchedKeys.push_back(key);
    }
}

void Input::applyLatchedKeys() {
    if (latchedKeys.empty()) return;
    for (const std::string &key : latchedKeys) {
        if (std::find(inputKeys.begin(), inputKeys.end(), key) == inputKeys.end()) inputKeys.push_back(key);
    }
    if (std::find(inputKeys.begin(), inputKeys.end(), "any") == inputKeys.end()) inputKeys.push_back("any");
    latchedKeys.clear();
}

void Input::latchMouse() {
    if (!mousePointer.isPressed || latchedMouse.pressed) return;
    latchedMouse.pressed = true;
    latchedMouse.x = mousePointer.x;
    latchedMouse.y = mousePointer.y;
    latchedMouse.button = mousePointer.mouseButton;
}

void Input::applyLatchedMouse() {
    if (latchedMouse.pressed && !mousePointer.isPressed) {
        mousePointer.isPressed = true;
        mousePointer.x = latchedMouse.x;
        mousePointer.y = latchedMouse.y;
        mousePointer.mouseButton = latchedMouse.button;
    }
    latchedMouse.pressed = false;
}

void Input::clearLatched() {
    latchedKeys.clear();
    latchedMouse.pressed = false;
}

void Input::startTextInput(const std::string &hintText, bool numberKeyboard) {
    if (globalInputDevice) globalInputDevice->startTextInput(hintText, numberKeyboard);
}

bool Input::isTextInputActive() {
    if (globalInputDevice) return globalInputDevice->isTextInputActive();
    return false;
}

void Input::endTextInput() {
    if (globalInputDevice) globalInputDevice->endTextInput();
}

std::string Input::openSoftwareKeyboard(const char *hintText) {
    std::string answer;
    if (const char *automatic = std::getenv("SE_AUTOANSWER"); automatic != nullptr) answer = automatic;
    else if (globalInputDevice) answer = globalInputDevice->openSoftwareKeyboard(hintText);
    Replay::recordAnswer(answer);
    return answer;
}

void Input::setClipboardText(const std::string &text) {
    appClipboard = text;
    if (globalInputDevice) globalInputDevice->setClipboardText(text);
}

bool Input::sendTypedText(const std::string &text) {
    if (!textEditorActive) return false;
    TextEvent event;
    event.text = text;
    textEvents.push_back(std::move(event));
    return true;
}

bool Input::sendTextKey(TextKey key, uint8_t mods) {
    if (!textEditorActive) return false;
    TextEvent event;
    event.type = TextEvent::Type::Key;
    event.key = key;
    event.mods = mods;
    textEvents.push_back(std::move(event));
    return true;
}

std::string Input::getClipboardText() {
    std::string system;
    if (globalInputDevice && globalInputDevice->getClipboardText(system)) return system;
    return appClipboard;
}

void Input::setInputViewport(int x, int y, int w, int h) {
    inputViewportX = x;
    inputViewportY = y;
    inputViewportW = w;
    inputViewportH = h;
}

void Input::clearInputViewport() {
    inputViewportW = 0;
    inputViewportH = 0;
}

bool Input::hasInputViewport() {
    return inputViewportW > 0 && inputViewportH > 0;
}

void Input::applyInputViewportOffset(int &x, int &y) {
    if (!hasInputViewport()) return;
    x -= inputViewportX;
    y -= inputViewportY;
}

void Input::scaleViewportToRenderSpace(int &x, int &y, int renderWidth, int renderHeight) {
    if (!hasInputViewport()) return;
    x = static_cast<int>(x * (static_cast<float>(renderWidth) / inputViewportW));
    y = static_cast<int>(y * (static_cast<float>(renderHeight) / inputViewportH));

    x = std::clamp(x, 0, renderWidth);
    y = std::clamp(y, 0, renderHeight);
}

static double scratchMouseCoordinate(double value) {
    if (Scratch::miscellaneousLimits) return std::floor(value + 0.5);
    return std::floor(value * 1000.0 + 0.5) / 1000.0;
}

double Input::mouseX() { return scratchMouseCoordinate(mousePointer.x); }
double Input::mouseY() { return scratchMouseCoordinate(mousePointer.y); }
float Input::mouseTouchX() { return mousePointer.isUnplaced ? INFINITY : std::floor(mousePointer.x); }
float Input::mouseTouchY() { return std::ceil(mousePointer.y); }

void Input::clampMouseToStage() {
    mousePointer.x = std::clamp(mousePointer.x, -Scratch::projectWidth * 0.5, Scratch::projectWidth * 0.5);
    mousePointer.y = std::clamp(mousePointer.y, -Scratch::projectHeight * 0.5, Scratch::projectHeight * 0.5);
}

void *Input::inputWindowHandleOverride = nullptr;

void Input::setInputWindowHandle(void *handle) {
    inputWindowHandleOverride = handle;
}

void Input::clearInputWindowHandle() {
    inputWindowHandleOverride = nullptr;
}

void Input::applyControls(std::string controlsFilePath) {
    Input::inputControls.clear();
    GamepadConfig::setCustomControls(false);

    if (controlsFilePath != "" && Scratch::projectType == ProjectType::UNEMBEDDED) {
        // Load controls from file
        std::ifstream file(controlsFilePath);
        if (file.is_open()) {
            Log::log("Loading controls from file: " + controlsFilePath);
            const std::string controlsText((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            const sejson::Doc controlsDoc = sejson::Doc::parse(controlsText);
            const sejson::Value controlsJson = controlsDoc.root();

            // Access the "controls" object specifically
            if (controlsJson.contains("controls")) {
                const sejson::Value controls = controlsJson["controls"];

                for (const auto &[keyView, value] : controls.items()) {
                    const std::string key(keyView);

                    if (key.empty() || value.empty())
                        continue;

                    // A key can be bound to several physical inputs.
                    auto bind = [&key](const sejson::Value &button) {
                        if (!button.is_string())
                            return;

                        const std::string name = button.get<std::string>();
                        if (name.empty())
                            return;

                        Input::inputControls[name] = key;
                        Log::log("Loaded control: " + key + " -> " + name);
                    };
                    if (value.is_array()) {
                        for (const auto &button : value)
                            bind(button);
                    } else {
                        bind(value);
                    }
                }
                file.close();
                GamepadConfig::setCustomControls(true);
                return;
            } else {
                Log::logWarning("settings file does not contain controls.");
                file.close();
            }
        } else {
            Log::logWarning("Failed to open controls file: " + controlsFilePath);
        }
    }

    // Default controls
    for (size_t i = 0; i < static_cast<size_t>(SCRATCH_KEY_INDEX::COUNT); i++) {
        Input::inputControls[CONTROLLER_STRINGS[i]] = SCRATCH_CONTROLS[i];
    }
}

void Input::buttonPress(std::string button) {
    Input::inputButtons.push_back(button);
    if (!GamepadConfig::overridesKeys() && Input::inputControls.find(button) != Input::inputControls.end()) {
        Input::inputKeys.push_back(Input::inputControls[button]);
    }
}

std::string Input::convertToKey(const Value keyName, const bool uppercaseKeys) {
    if (keyName.isDouble()) {
        const double key = keyName.get<double>();
        if (key >= 48 && key <= 90) {
            return std::string(1, std::tolower(static_cast<char>(static_cast<int>(key))));
        }

        switch (static_cast<int>(key)) {
        case 32:
            return "space";
            break;
        case 37:
            return "left arrow";
            break;
        case 38:
            return "up arrow";
            break;
        case 39:
            return "right arrow";
            break;
        case 40:
            return "down arrow";
            break;
        };
    }

    std::string key = keyName.get<std::string>();

    if (uppercaseKeys) {
        if (key == "SPACE") return "space";
        if (key == "LEFT") return "left arrow";
        if (key == "RIGHT") return "right arrow";
        if (key == "UP") return "up arrow";
        if (key == "DOWN") return "down arrow";
    }

    static constexpr const char *namedKeys[] = {"space", "left arrow", "up arrow", "right arrow", "down arrow", "enter", "any",
                                                "backspace", "delete", "shift", "caps lock", "scroll lock", "control", "escape",
                                                "insert", "home", "end", "page up", "page down", "back"};
    for (const char *named : namedKeys)
        if (key == named) return key;
    if (key == "\r") return "enter";
    if (key == "\x1b") return "escape";
    if (key == " ") return "space";

    std::transform(key.begin(), key.end(), key.begin(), ::tolower);
    if (key.length() > 0) {
        key = key.substr(0, 1);
    }

    return key;
}

bool Input::checkSequenceMatch(const std::vector<std::string> sequence) {
    if (inputBuffer.size() >= sequence.size()) {
        std::vector<std::string> slicedBuffer((Input::inputBuffer).end() - sequence.size(), Input::inputBuffer.end());
        for (unsigned int i = 0; i < sequence.size(); i++) {
            if (sequence[i] != slicedBuffer[i]) return false;
        }
        return true;
    }
    return false;
}