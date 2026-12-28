
#pragma once
#include "types.hpp"
#include <array>
#include <renderer.hpp>
#include <string>

namespace UI {

enum StyleId : uint8_t {
    None,
    Tab,
    TabPressed,
    Toggle,
    TogglePressed,
    ProjectButton,
    Button,
    PageButton,
    TransparentButton,
    MonitorPanel,
    MonitorLarge,
    MonitorValue,
    MonitorListBar,
    MonitorListItem,
    MonitorSliderTrack,
    MonitorSliderHandle,
    AskBox,
    AskTextInput,
    AskConfirm,
    KeyboardBackground,
    KeyboardKey,
    TextField,
    BannerButton,
    Popover,
};

struct StateStyle {
    Color color;
    Color textColor;
    CornerRadii round;
    Color borderColor;
    uint8_t borderThickness = 0;
};

struct Style {
    StateStyle normal, focused, pressed;
    uint8_t has = 0;
    bool tint = false;
    uint8_t fadeMs = 40;

    bool borderInside = false;

    const StateStyle &get(uint8_t state) const {
        if ((state & StateFlag::Pressed) && (has & StateFlag::Pressed)) return pressed;
        if ((state & (StateFlag::Focused | StateFlag::Pressed)) && (has & StateFlag::Focused)) return focused;
        return normal;
    }
};

struct Palette {
    Color text = {255, 255, 255, 255};
    Color textMuted = {220, 220, 220, 255};
    Color textError = {255, 120, 120, 255};
    Color textRecording = {255, 150, 150, 255};
    Color textReplaying = {170, 235, 180, 255};
    Color textHint = {255, 255, 255, 150};
    Color textFieldHint = {255, 255, 255, 120};
    Color selection = {164, 114, 160, 255};
    Color accent = {218, 144, 226, 255};

    Color textOnCard = {0, 0, 0, 255};
    Color textOnCardBody = {40, 40, 50, 255};
    Color textOnCardSecondary = {60, 60, 60, 255};
    Color textOnCardMuted = {90, 90, 100, 255};
    Color textOnCardHeading = {60, 30, 70, 255};
    Color textOnKey = {76, 76, 76, 255};

    Color background = {68, 44, 66, 255};
    Color page = {118, 75, 114, 255};
    Color pagePanel = {118, 75, 114, 240};
    Color panel = {86, 54, 83, 255};
    Color card = {225, 225, 235, 255};
    Color banner = {255, 222, 120, 255};
    Color scrim = {0, 0, 0, 110};
    Color scrimLight = {0, 0, 0, 70};

    Color scrollbar = {156, 105, 156, 150};

    bool monochrome = false;
};

class Theme {
  public:
    static constexpr size_t MAX_STYLES = 32;

    Theme() = delete;

    // TODO: load from a file
    static void load();
    static void loadMenuFonts();
    static void loadIngameFonts();

    static const Style &get(uint8_t id) {
        return styles[id < MAX_STYLES ? id : static_cast<uint8_t>(StyleId::None)];
    }

    static Palette palette;
    static std::array<std::string, 2> fonts;
    static std::array<Style, MAX_STYLES> styles;
};

} // namespace UI
