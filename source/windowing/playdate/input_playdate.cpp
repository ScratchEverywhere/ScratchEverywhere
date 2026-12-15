#include "input_playdate.hpp"
#include <algorithm>
#include <blockExecutor.hpp>
#include <gamepad_config.hpp>
#include <input.hpp>
#include <log.hpp>
#include <menuManager.hpp>
#include <playdate.hpp>
#include <renderer.hpp>
#include <string>
#include <unzip.hpp>
#include <vector>

namespace {
PDMenuItem *pauseMenuItem = nullptr;
bool pauseRequested = false;

void onPauseSelected(void *) {
    pauseRequested = true;
}

void syncPauseMenuItem() {
    const bool wanted = MenuManager::currentMenu == MenuId::Ingame;
    if (wanted && !pauseMenuItem) {
        pauseMenuItem = se_pd->system->addMenuItem("Pause", onPauseSelected, nullptr);
    } else if (!wanted && pauseMenuItem) {
        se_pd->system->removeMenuItem(pauseMenuItem);
        pauseMenuItem = nullptr;
        pauseRequested = false;
    }
}

enum class CrankMode { BothAxes,
                       Horizontal,
                       Vertical,
                       None };
CrankMode crankMode = CrankMode::None;
bool crankModeLoaded = false;

CrankMode readCrankMode() {
    const auto setting = Unzip::getSetting("crankMode");
    if (!setting.is_string()) return CrankMode::None;
    const std::string value = setting.get<std::string>();
    if (value == "both") return CrankMode::BothAxes;
    if (value == "vertical") return CrankMode::Vertical;
    if (value == "horizontal") return CrankMode::Horizontal;
    return CrankMode::None;
}

void moveMouseWithCrank(float degrees, bool bHeld) {
    constexpr float UnitsPerDegree = 2.0f;
    static float remainderX = 0.0f, remainderY = 0.0f;

    const bool vertical = crankMode == CrankMode::Vertical || (crankMode == CrankMode::BothAxes && bHeld);
    if (vertical) remainderY -= degrees * UnitsPerDegree;
    else remainderX += degrees * UnitsPerDegree;

    const int stepX = static_cast<int>(remainderX), stepY = static_cast<int>(remainderY);
    remainderX -= stepX;
    remainderY -= stepY;
    Input::mousePointer.x += stepX;
    Input::mousePointer.y += stepY;
    Input::clampMouseToStage();

    if (crankMode == CrankMode::BothAxes) Input::mousePointer.isMoving = true;
}

bool keyboardOpen = false;
int keyboardLeft = Playdate::ScreenWidth;
std::string keyboardHint;

int onKeyboardLeft(lua_State *) {
    keyboardLeft = se_pd->lua->getArgInt(1);
    return 0;
}

int onKeyboardChanged(lua_State *) {
    if (!keyboardOpen) return 0;
    const char *text = se_pd->lua->getArgString(1);
    Input::inputText = text ? text : "";
    return 0;
}

int onKeyboardClosed(lua_State *) {
    if (!keyboardOpen) return 0;
    Input::textAccepted = se_pd->lua->getArgBool(1) != 0;
    const char *text = se_pd->lua->getArgString(2);
    Input::inputText = text ? text : "";
    keyboardOpen = false;
    return 0;
}
} // namespace

bool Playdate::consumePauseRequest() {
    const bool requested = pauseRequested;
    pauseRequested = false;
    return requested;
}

void Playdate::registerLua() {
    const char *err = nullptr;
    if (!se_pd->lua->addFunction(onKeyboardChanged, "se_keyboardChanged", &err) ||
        !se_pd->lua->addFunction(onKeyboardClosed, "se_keyboardClosed", &err) ||
        !se_pd->lua->addFunction(onKeyboardLeft, "se_keyboardLeft", &err))
        se_pd->system->logToConsole("Could not register the keyboard bridge: %s", err ? err : "?");
}

static std::vector<std::string> wrapText(LCDFont *font, const std::string &text, int maxWidth) {
    const auto *gfx = se_pd->graphics;
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = start;
        size_t lastSpace = std::string::npos;
        while (end < text.size()) {
            size_t next = end + 1;
            while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0) == 0x80)
                next++;
            if (end > start && gfx->getTextWidth(font, text.c_str() + start, next - start, kUTF8Encoding, 0) > maxWidth) break;
            if (text[end] == ' ') lastSpace = end;
            end = next;
        }
        if (end < text.size() && lastSpace != std::string::npos && lastSpace > start) end = lastSpace + 1;
        lines.push_back(text.substr(start, end - start));
        start = end;
    }
    if (lines.empty()) lines.emplace_back();
    return lines;
}

void Playdate::drawKeyboardOverlay() {
    if (!keyboardOpen) return;
    const int width = std::min(keyboardLeft, Playdate::ScreenWidth) - 8;
    if (width < 60) return;

    static LCDFont *font = nullptr;
    if (!font) {
        const char *err = nullptr;
        font = se_pd->graphics->loadFont("/System/Fonts/Roobert-11-Medium.pft", &err);
        if (!font) font = se_pd->graphics->loadFont("/System/Fonts/Roobert-10-Bold.pft", &err);
    }
    if (!font) return;

    const auto *gfx = se_pd->graphics;
    const int lineHeight = gfx->getFontHeight(font);
    constexpr int Padding = 8;
    const int textWidth = width - Padding * 2;

    const std::vector<std::string> hint = keyboardHint.empty() ? std::vector<std::string>() : wrapText(font, keyboardHint, textWidth);
    std::vector<std::string> text = wrapText(font, Input::inputText + "|", textWidth);

    const int maxLines = std::max(2, (Playdate::ScreenHeight - Padding * 4) / lineHeight);
    size_t hintLines = std::min<size_t>(hint.size(), maxLines / 2);
    const size_t textRoom = maxLines - hintLines;
    if (text.size() > textRoom) text.erase(text.begin(), text.end() - textRoom);

    const int lineCount = static_cast<int>(hintLines + text.size());
    const int boxHeight = lineCount * lineHeight + Padding * 2 + (hintLines ? Padding : 0);
    const int y = (Playdate::ScreenHeight - boxHeight) / 2;

    gfx->clearClipRect();
    gfx->setDrawMode(kDrawModeCopy);
    gfx->fillRect(4, y, width, boxHeight, kColorWhite);
    gfx->drawRect(4, y, width, boxHeight, kColorBlack);
    gfx->setFont(font);

    int lineY = y + Padding;
    for (size_t i = 0; i < hintLines; i++, lineY += lineHeight)
        gfx->drawText(hint[i].c_str(), hint[i].size(), kUTF8Encoding, 4 + Padding, lineY);
    if (hintLines) lineY += Padding;
    for (const std::string &line : text) {
        gfx->drawText(line.c_str(), line.size(), kUTF8Encoding, 4 + Padding, lineY);
        lineY += lineHeight;
    }
}

void InputDevice_Playdate::startTextInput(const std::string &hintText, bool) {
    if (keyboardOpen) return;
    keyboardHint = hintText;
    const char *err = nullptr;
    se_pd->lua->pushString(Input::inputText.c_str());
    if (!se_pd->lua->callFunction("se_showKeyboard", 1, &err)) {
        Log::logError(std::string("Could not open the system keyboard: ") + (err ? err : "?"));
        return;
    }
    Input::textAccepted = false;
    keyboardOpen = true;
}

bool InputDevice_Playdate::isTextInputActive() {
    return keyboardOpen;
}

void InputDevice_Playdate::endTextInput() {
    if (!keyboardOpen) return;
    keyboardOpen = false;
    const char *err = nullptr;
    se_pd->lua->callFunction("se_hideKeyboard", 0, &err);
}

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

    syncPauseMenuItem();

    if (keyboardOpen) return;

    PDButtons held = static_cast<PDButtons>(0);
    se_pd->system->getButtonState(&held, nullptr, nullptr);

    if (held & kButtonUp) Input::buttonPress("dpadUp");
    if (held & kButtonDown) Input::buttonPress("dpadDown");
    if (held & kButtonLeft) Input::buttonPress("dpadLeft");
    if (held & kButtonRight) Input::buttonPress("dpadRight");
    if (held & kButtonB) Input::buttonPress("B");

    const bool playing = MenuManager::currentMenu == MenuId::Ingame;
    if (playing && !crankModeLoaded) crankMode = readCrankMode();
    crankModeLoaded = playing;

    const bool aIsClick = playing && crankMode == CrankMode::BothAxes && !se_pd->system->isCrankDocked();
    if (aIsClick) {
        if (held & kButtonA) {
            Input::mousePointer.isPressed = true;
            Input::mousePointer.mouseButton = Input::Mouse::LEFT;
        }
        held = static_cast<PDButtons>(held & ~kButtonA);
    } else if (held & kButtonA) {
        Input::buttonPress("A");
    }

    constexpr float CrankDegreesPerClick = 50.0f;
    static float crankAccumulated = 0.0f;
    const float crankChange = se_pd->system->getCrankChange();
    if (playing) {
        crankAccumulated = 0.0f;
        if (crankMode != CrankMode::None) moveMouseWithCrank(crankChange, (held & kButtonB) != 0);
    } else {
        crankAccumulated += crankChange;
        if (crankAccumulated >= CrankDegreesPerClick) {
            crankAccumulated -= CrankDegreesPerClick;
            Input::buttonPress("shoulderR");
        } else if (crankAccumulated <= -CrankDegreesPerClick) {
            crankAccumulated += CrankDegreesPerClick;
            Input::buttonPress("shoulderL");
        }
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
