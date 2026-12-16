#include "gamepad_config.hpp"
#include "input.hpp"
#include <algorithm>
#include <input_strings.hpp>
#include <log.hpp>
#ifdef ENABLE_MENU
#include <menuManager.hpp>
#endif
#include <platforms/timer.hpp>
#include <se_json.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

bool customControls = false;
constexpr const char *magic = " // _gamepad_";
constexpr float buttonThreshold = 0.5f;

enum class MappingType : uint8_t { None,
                                   Key,
                                   MouseDown,
                                   VirtualCursor };
enum class CursorAction : uint8_t { None,
                                    PlusX,
                                    MinusX,
                                    PlusY,
                                    MinusY };

struct Mapping {
    MappingType type = MappingType::None;
    std::string high;
    std::string low;
    CursorAction cursorHigh = CursorAction::None;
    CursorAction cursorLow = CursorAction::None;
    float sensitivity = 10.0f;
};

struct PadConfig {
    std::string id;
    int index = 0;
    std::vector<Mapping> buttons;
    std::vector<Mapping> axes;
};

std::vector<PadConfig> configs;
const PadConfig *active = nullptr;

// Virtual cursor in Scratch stage coordinates.
float cursorX = 0.0f;
float cursorY = 0.0f;
bool cursorMovedThisFrame = false;
bool cursorDown = false;
bool cursorEverMoved = false;
int cursorVisibleFrames = 0;
Timer updateClock;

CursorAction parseAction(const std::string &s) {
    if (s == "+x") return CursorAction::PlusX;
    if (s == "-x") return CursorAction::MinusX;
    if (s == "+y") return CursorAction::PlusY;
    if (s == "-y") return CursorAction::MinusY;
    return CursorAction::None;
}

Mapping parseMapping(const sejson::Value &v) {
    Mapping m;
    if (!v.is_object()) return m;
    const std::string type = v.value("type", "");
    if (type == "key") {
        m.type = MappingType::Key;
        const sejson::Value high = v["high"];
        const sejson::Value low = v["low"];
        if (high.is_string() && !high.get<std::string>().empty()) m.high = GamepadConfig::scratchKeyFromDomKey(high.get<std::string>());
        if (low.is_string() && !low.get<std::string>().empty()) m.low = GamepadConfig::scratchKeyFromDomKey(low.get<std::string>());
        if (m.high.empty() && m.low.empty()) m.type = MappingType::None;
    } else if (type == "mousedown") {
        m.type = MappingType::MouseDown;
    } else if (type == "virtual_cursor") {
        m.type = MappingType::VirtualCursor;
        m.cursorHigh = parseAction(v.value("high", ""));
        m.cursorLow = parseAction(v.value("low", ""));
        m.sensitivity = v.value("sensitivity", 10.0f);
        if (m.cursorHigh == CursorAction::None && m.cursorLow == CursorAction::None) m.type = MappingType::None;
    }
    return m;
}

std::vector<Mapping> parseMappingList(const sejson::Value &list, size_t length) {
    std::vector<Mapping> out(length);
    if (!list.is_array()) return out;
    const size_t n = std::min(length, list.size());
    for (size_t i = 0; i < n; i++)
        out[i] = parseMapping(list[i]);
    return out;
}

bool parsePad(const sejson::Value &entry, PadConfig &out) {
    const sejson::Value settings = entry["settings"];
    if (!settings.is_object() || !settings["buttons"].is_array() || !settings["axes"].is_array()) return false;
    out.id = entry.value("id", "");
    out.index = entry.value("index", 0);
    out.buttons = parseMappingList(settings["buttons"], GamepadConfig::ButtonCount);
    out.axes = parseMappingList(settings["axes"], GamepadConfig::AxisCount);
    return true;
}

void applyCursorAction(CursorAction action, float amount) {
    switch (action) {
    case CursorAction::PlusX:
        cursorX += amount;
        break;
    case CursorAction::MinusX:
        cursorX -= amount;
        break;
    case CursorAction::PlusY:
        cursorY += amount;
        break;
    case CursorAction::MinusY:
        cursorY -= amount;
        break;
    default:
        return;
    }
    cursorMovedThisFrame = true;
}

void addKey(const std::string &key) {
    if (key.empty()) return;
    if (std::find(Input::inputKeys.begin(), Input::inputKeys.end(), key) == Input::inputKeys.end())
        Input::inputKeys.push_back(key);
}

bool applyMapping(const Mapping &m, float value, bool isAxis, float axisDeadzone, float dtMs) {
    switch (m.type) {
    case MappingType::Key: {
        if (customControls) return false;
        const float threshold = isAxis ? axisDeadzone : buttonThreshold;
        if (value >= threshold) addKey(m.high);
        else if (value <= -threshold) addKey(m.low);
        return false;
    }
    case MappingType::MouseDown:
        return std::abs(value) >= (isAxis ? axisDeadzone : buttonThreshold);
    case MappingType::VirtualCursor: {
        CursorAction action = CursorAction::None;
        if (value >= axisDeadzone) action = m.cursorHigh;
        else if (value <= -axisDeadzone) action = m.cursorLow;
        if (action == CursorAction::None) return false;
        const float multiplier = (std::abs(value) - axisDeadzone) / (1.0f - axisDeadzone);
        applyCursorAction(action, multiplier * multiplier * m.sensitivity * dtMs);
        return false;
    }
    default:
        return false;
    }
}

} // namespace

std::string GamepadConfig::scratchKeyFromDomKey(const std::string &domKey) {
    if (domKey == " ") return "space";
    if (domKey == "ArrowUp") return "up arrow";
    if (domKey == "ArrowDown") return "down arrow";
    if (domKey == "ArrowLeft") return "left arrow";
    if (domKey == "ArrowRight") return "right arrow";
    std::string key = domKey;
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
    return key;
}

void GamepadConfig::clear() {
    configs.clear();
    active = nullptr;
    cursorDown = false;
    cursorMovedThisFrame = false;
    cursorEverMoved = false;
    cursorVisibleFrames = 0;
}

bool GamepadConfig::isGamepadComment(const std::string &text) {
    return text.find(magic) != std::string::npos;
}

bool GamepadConfig::parseComment(const std::string &text) {
    size_t lineStart = 0;
    std::string jsonText;
    const size_t magicLen = std::char_traits<char>::length(magic);
    while (lineStart <= text.size()) {
        size_t lineEnd = text.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = text.size();
        std::string line = text.substr(lineStart, lineEnd - lineStart);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() >= magicLen && line.compare(line.size() - magicLen, magicLen, magic) == 0) {
            jsonText = line.substr(0, line.size() - magicLen);
            break;
        }
        lineStart = lineEnd + 1;
    }
    if (jsonText.empty()) return false;

    const sejson::Doc doc = sejson::Doc::parse(jsonText);
    if (!doc) {
        Log::logWarning("Gamepad config comment has invalid JSON.");
        return false;
    }
    const sejson::Value root = doc.root();

    std::vector<PadConfig> parsed;
    if (root.is_array()) {
        for (const auto &pair : root) {
            if (!pair.is_array() || pair.size() < 2) continue;
            PadConfig pad;
            if (parsePad(pair[1], pad)) parsed.push_back(std::move(pad));
        }
    } else if (root.is_object() && root["buttons"].is_array() && root["axes"].is_array()) {
        PadConfig pad;
        pad.buttons = parseMappingList(root["buttons"], ButtonCount);
        pad.axes = parseMappingList(root["axes"], AxisCount);
        parsed.push_back(std::move(pad));
    }
    if (parsed.empty()) return false;

    clear();
    configs = std::move(parsed);
    active = &configs.front();
    for (const auto &pad : configs) {
        if (pad.index == 0) {
            active = &pad;
            break;
        }
    }
    Log::log("Loaded gamepad addon config (" + std::to_string(configs.size()) + " controller mapping(s)).");
    return true;
}

namespace {
bool backendSupported = false;
bool mouseModeEnabled = true;
Timer defaultCursorClock;

struct NameSlot {
    int button = -1;
    int axis = -1;
    float axisSign = 0.0f;
};

const std::unordered_map<std::string, NameSlot> &nameSlots() {
    static const std::unordered_map<std::string, NameSlot> slots = [] {
        std::unordered_map<std::string, NameSlot> m;
        auto button = [&](SCRATCH_KEY_INDEX key, int index) { m[CONTROLLER_STRINGS[static_cast<int>(key)]].button = index; };
        auto axis = [&](SCRATCH_KEY_INDEX key, int index, float sign) {
            auto &slot = m[CONTROLLER_STRINGS[static_cast<int>(key)]];
            slot.axis = index;
            slot.axisSign = sign;
        };
        button(SCRATCH_KEY_INDEX::A, 0);
        button(SCRATCH_KEY_INDEX::B, 1);
        button(SCRATCH_KEY_INDEX::X, 2);
        button(SCRATCH_KEY_INDEX::Y, 3);
        button(SCRATCH_KEY_INDEX::SHOULDER_L, 4);
        button(SCRATCH_KEY_INDEX::SHOULDER_R, 5);
        button(SCRATCH_KEY_INDEX::LEFT_TRIGGER, 6);
        button(SCRATCH_KEY_INDEX::RIGHT_TRIGGER, 7);
        button(SCRATCH_KEY_INDEX::BACK, 8);
        button(SCRATCH_KEY_INDEX::START, 9);
        button(SCRATCH_KEY_INDEX::L_STICK_PRESSED, 10);
        button(SCRATCH_KEY_INDEX::R_STICK_PRESSED, 11);
        button(SCRATCH_KEY_INDEX::DPAD_UP, 12);
        button(SCRATCH_KEY_INDEX::DPAD_DOWN, 13);
        button(SCRATCH_KEY_INDEX::DPAD_LEFT, 14);
        button(SCRATCH_KEY_INDEX::DPAD_RIGHT, 15);
        axis(SCRATCH_KEY_INDEX::L_STICK_RIGHT, 0, 1.0f);
        axis(SCRATCH_KEY_INDEX::L_STICK_LEFT, 0, -1.0f);
        axis(SCRATCH_KEY_INDEX::L_STICK_DOWN, 1, 1.0f);
        axis(SCRATCH_KEY_INDEX::L_STICK_UP, 1, -1.0f);
        axis(SCRATCH_KEY_INDEX::R_STICK_RIGHT, 2, 1.0f);
        axis(SCRATCH_KEY_INDEX::R_STICK_LEFT, 2, -1.0f);
        axis(SCRATCH_KEY_INDEX::R_STICK_DOWN, 3, 1.0f);
        axis(SCRATCH_KEY_INDEX::R_STICK_UP, 3, -1.0f);
        return m;
    }();
    return slots;
}
} // namespace

void GamepadConfig::setBackendSupported(bool supported) {
    backendSupported = supported;
}

void GamepadConfig::setCustomControls(bool hasCustomControls) {
    customControls = hasCustomControls;
}

bool GamepadConfig::isActive() {
    if (active == nullptr || !backendSupported) return false;
#ifdef ENABLE_MENU
    if (MenuManager::currentMenu != MenuId::Ingame) return false;
#endif
    return true;
}

bool GamepadConfig::overridesKeys() {
    return isActive() && !customControls;
}

static GamepadConfig::State stateFromButtons(bool useAnalogSticks) {
    using namespace GamepadConfig;
    const bool swapFaceButtons = Input::getControllerType() == ControllerType::Nintendo;

    State state;
    for (const std::string &name : Input::inputButtons) {
        const auto it = nameSlots().find(name);
        if (it == nameSlots().end()) continue;
        const NameSlot &slot = it->second;
        if (slot.button >= 0) {
            int index = slot.button;
            if (swapFaceButtons && index <= 3) index ^= 1;
            state.buttons[index] = 1.0f;
        }
        if (slot.axis >= 0) state.axes[slot.axis] = slot.axisSign;
    }
    if (useAnalogSticks) {
        const float analog[AxisCount] = {Input::leftJoystick.first, Input::leftJoystick.second, Input::rightJoystick.first, Input::rightJoystick.second};
        for (int i = 0; i < AxisCount; i++)
            if (std::abs(analog[i]) > 0.0f) state.axes[i] = std::clamp(analog[i], -1.0f, 1.0f);
    }
    return state;
}

void GamepadConfig::updateFromButtons(bool allowMouseMode, bool useAnalogSticks) {
    const State state = stateFromButtons(useAnalogSticks);
    if (allowMouseMode && !isActive()) updateDefaultCursor(state);
    update(state);
}

void GamepadConfig::sampleFromButtons(bool useAnalogSticks) {
    sample(stateFromButtons(useAnalogSticks));
}

void GamepadConfig::sample(const State &state) {
    if (!isActive()) return;

    const float deadzone = std::clamp(Input::controllerDeadzonePercent() / 100.0f, 0.05f, 0.95f);
    bool mouseDown = false;
    auto apply = [&](const Mapping &mapping, float value, bool isAxis) {
        if (mapping.type == MappingType::Key || mapping.type == MappingType::MouseDown) mouseDown |= applyMapping(mapping, value, isAxis, deadzone, 0.0f);
    };
    for (int i = 0; i < ButtonCount; i++)
        apply(active->buttons[i], state.buttons[i], false);
    for (int i = 0; i < AxisCount; i++)
        apply(active->axes[i], state.axes[i], true);

    if (mouseDown) {
        Input::mousePointer.isPressed = true;
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
    }
}

void GamepadConfig::setMouseModeEnabled(bool enabled) {
    mouseModeEnabled = enabled;
}

void GamepadConfig::updateDefaultCursor(const State &state) {
    if (!mouseModeEnabled) {
        Input::mousePointer.isMoving = false;
        return;
    }
    const float dtMs = std::clamp(static_cast<float>(defaultCursorClock.getTimeMsDouble()), 0.0f, 100.0f);
    defaultCursorClock.start();

    const bool modifierHeld = state.buttons[4] >= buttonThreshold; // left shoulder
    Input::mousePointer.isMoving = modifierHeld;
    if (modifierHeld) {
        constexpr float speed = 0.2f;
        const float deadzone = std::clamp(Input::controllerDeadzonePercent() / 100.0f, 0.05f, 0.95f);
        float dx = 0.0f, dy = 0.0f;
        for (int axis = 0; axis < 2; axis++) {
            const float v = state.axes[axis];
            if (std::abs(v) < deadzone) continue;
            (axis == 0 ? dx : dy) += (std::abs(v) - deadzone) / (1.0f - deadzone) * (v < 0 ? -1.0f : 1.0f);
        }
        if (state.buttons[14] >= buttonThreshold) dx -= 1.0f;
        if (state.buttons[15] >= buttonThreshold) dx += 1.0f;
        if (state.buttons[12] >= buttonThreshold) dy -= 1.0f;
        if (state.buttons[13] >= buttonThreshold) dy += 1.0f;

        static float remX = 0.0f, remY = 0.0f;
        remX += dx * speed * dtMs;
        remY -= dy * speed * dtMs;
        const int stepX = static_cast<int>(remX), stepY = static_cast<int>(remY);
        remX -= stepX;
        remY -= stepY;
        Input::mousePointer.x += stepX;
        Input::mousePointer.y += stepY;
        if (state.buttons[5] >= buttonThreshold || state.buttons[7] >= buttonThreshold) Input::mousePointer.isPressed = true;
    }
    Input::clampMouseToStage();
}

void GamepadConfig::update(const State &state) {
    if (!isActive()) return;

    const float dtMs = std::clamp(static_cast<float>(updateClock.getTimeMsDouble()), 0.0f, 1000.0f);
    updateClock.start();

    if (!cursorEverMoved || !cursorMovedThisFrame) {
        cursorX = static_cast<float>(Input::mousePointer.x);
        cursorY = static_cast<float>(Input::mousePointer.y);
    }
    cursorMovedThisFrame = false;

    const float deadzone = std::clamp(Input::controllerDeadzonePercent() / 100.0f, 0.05f, 0.95f);
    bool mouseDown = false;
    for (int i = 0; i < ButtonCount; i++)
        mouseDown |= applyMapping(active->buttons[i], state.buttons[i], false, deadzone, dtMs);
    for (int i = 0; i < AxisCount; i++)
        mouseDown |= applyMapping(active->axes[i], state.axes[i], true, deadzone, dtMs);
    cursorDown = mouseDown;

    if (cursorMovedThisFrame) cursorEverMoved = true;
    if (cursorMovedThisFrame || cursorDown) {
        cursorX = std::clamp(cursorX, -Scratch::projectWidth * 0.5f, Scratch::projectWidth * 0.5f);
        cursorY = std::clamp(cursorY, -Scratch::projectHeight * 0.5f, Scratch::projectHeight * 0.5f);
    }
}

void GamepadConfig::applyCursor() {
    if (!isActive() || Input::sampling) return;
    if (cursorMovedThisFrame) {
        Input::mousePointer.x = static_cast<int>(cursorX);
        Input::mousePointer.y = static_cast<int>(cursorY);
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
    }
    if (cursorDown) {
        Input::mousePointer.isPressed = true;
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
    }
    if (cursorMovedThisFrame || cursorDown) cursorVisibleFrames = 180;
    else if (cursorVisibleFrames > 0) cursorVisibleFrames--;
    if (cursorVisibleFrames > 0) Input::mousePointer.isMoving = true;
}
