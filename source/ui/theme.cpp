#include "theme.hpp"

namespace UI {

#ifdef __PLAYDATE__
namespace PlaydateFonts {
constexpr const char *system = "/System/Fonts/Roobert-10-Bold.pft";
} // namespace PlaydateFonts

static void loadPlaydateTheme();
#endif

Palette Theme::palette;
std::array<std::string, 2> Theme::fonts;
std::array<Style, Theme::MAX_STYLES> Theme::styles;

void Theme::loadMenuFonts() {
#ifdef __PLAYDATE__
    fonts[0] = PlaydateFonts::system;
    fonts[1] = PlaydateFonts::system;
#elif defined(__NDS__)
    fonts[0] = "gfx/ingame/fonts/Grand9KPixel";
    fonts[1] = "gfx/ingame/fonts/Grand9KPixel";
#else
    fonts[0] = "gfx/menu/RedditSansFudge-Bold";
    fonts[1] = "gfx/menu/RedditSansFudge-Regular";
#endif
}

void Theme::loadIngameFonts() {
#ifdef __PLAYDATE__
    fonts[0] = PlaydateFonts::system;
    fonts[1] = PlaydateFonts::system;
#elif defined(__NDS__)
    fonts[0] = "gfx/ingame/fonts/Grand9KPixel";
    fonts[1] = "gfx/ingame/fonts/Grand9KPixel";
#else
    fonts[0] = "gfx/ingame/fonts/NotoSans-Medium";
    fonts[1] = "gfx/ingame/fonts/NotoSerif-Regular";
#endif
}

// just a default theme for now, later i want this to load from a file
void Theme::load() {
    palette = Palette{};
    styles[StyleId::None] = {
        .normal = {.color = {0, 0, 0, 0}},
        .has = 0,
    };
    styles[StyleId::Tab] = {
        .normal = {.color = {92, 60, 90, 255}, .round = CornerRadii::bottom(12)},
        .focused = {.color = {134, 88, 130, 255}, .round = CornerRadii::bottom(12)},
        .pressed = {.color = {118, 75, 114, 255}, .round = CornerRadii::bottom(12)},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::TabPressed] = {
        .normal = {.color = {118, 75, 114, 255}, .round = CornerRadii::bottom(12)},
    };
    styles[StyleId::Toggle] = {
        .normal = {.color = {78, 50, 70, 255}, .round = CornerRadii::all(12)},
        .fadeMs = 70,
    };
    styles[StyleId::TogglePressed] = {
        .normal = {.color = {255, 151, 46, 255}, .round = CornerRadii::all(12)},
        .fadeMs = 70,
    };
    styles[StyleId::ProjectButton] = {
        .normal = {.color = {225, 225, 235, 255}, .round = CornerRadii::all(8), .borderColor = {92, 60, 90, 255}, .borderThickness = 12},
        .focused = {.color = {236, 234, 242, 255}, .round = CornerRadii::all(8), .borderColor = {164, 114, 160, 255}, .borderThickness = 12},
        .pressed = {.color = {205, 202, 216, 255}, .round = CornerRadii::all(8), .borderColor = {134, 88, 130, 255}, .borderThickness = 12},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::Button] = {
        .normal = {.color = {92, 60, 90, 255}, .round = CornerRadii::all(8)},
        .focused = {.color = {134, 88, 130, 255}, .round = CornerRadii::all(8)},
        .pressed = {.color = {156, 108, 152, 255}, .round = CornerRadii::all(8)},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::TransparentButton] = {
        .normal = {.color = {0, 0, 0, 0}, .round = CornerRadii::all(8)},
        .focused = {.color = {134, 88, 130, 255}, .round = CornerRadii::all(8)},
        .pressed = {.color = {152, 104, 148, 255}, .round = CornerRadii::all(8)},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::BannerButton] = {
        .normal = {.color = {232, 184, 60, 255}, .textColor = {0, 0, 0, 255}, .round = CornerRadii::all(6)},
        .focused = {.color = {248, 204, 84, 255}, .textColor = {0, 0, 0, 255}, .round = CornerRadii::all(6)},
        .pressed = {.color = {208, 160, 36, 255}, .textColor = {0, 0, 0, 255}, .round = CornerRadii::all(6)},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::Popover] = {
        .normal = {.color = {68, 44, 66, 255}, .round = CornerRadii::all(12)},
    };
    styles[StyleId::PageButton] = {
        .normal = {.color = {255, 255, 255, 255}, .round = CornerRadii::all(3), .borderColor = {194, 204, 217, 255}, .borderThickness = 2},
        .focused = {.color = {229, 240, 255, 255}, .round = CornerRadii::all(3), .borderColor = {194, 204, 217, 255}, .borderThickness = 2},
        .pressed = {.color = {194, 204, 217, 255}, .round = CornerRadii::all(3), .borderColor = {194, 204, 217, 255}, .borderThickness = 2},
        .has = StateFlag::Pressed | StateFlag::Focused};
    styles[StyleId::AskBox] = {
        .normal = {.color = {255, 255, 255, 255}, .round = CornerRadii::all(4), .borderColor = {217, 217, 217, 255}, .borderThickness = 3}};
    styles[StyleId::AskTextInput] = {
        .normal = {.color = {255, 255, 255, 255}, .round = CornerRadii::all(15), .borderColor = {217, 217, 217, 255}, .borderThickness = 2},
        .focused = {.color = {255, 255, 255, 255}, .round = CornerRadii::all(15), .borderColor = {0, 115, 253, 255}, .borderThickness = 4},
        .pressed = {.color = {255, 255, 255, 255}, .round = CornerRadii::all(15), .borderColor = {100, 200, 255, 255}, .borderThickness = 8},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::AskConfirm] = {
        .normal = {.color = {0, 115, 253, 255}, .round = CornerRadii::all(15)},
        .focused = {.color = {100, 200, 255, 255}, .round = CornerRadii::all(15)},
        .pressed = {.color = {100, 200, 255, 255}, .round = CornerRadii::all(15)},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::KeyboardBackground] = {
        .normal = {.color = {194, 204, 217, 255}},
    };
    styles[StyleId::KeyboardKey] = {
        .normal = {.color = {228, 240, 255, 255}},
        .focused = {.color = {0, 115, 253, 255}},
        .pressed = {.color = {100, 200, 255, 255}},
        .has = StateFlag::Pressed | StateFlag::Focused,
    };
    styles[StyleId::TextField] = {
        .normal = {.color = {92, 60, 90, 255}, .round = CornerRadii::all(8)},
        .focused = {.color = {104, 68, 102, 255}, .round = CornerRadii::all(8), .borderColor = {164, 114, 160, 255}, .borderThickness = 6},
        .has = StateFlag::Focused,
    };
    const Color monitorBorder = {194, 204, 217, 255};
    styles[StyleId::MonitorPanel] = {.normal = {.color = {229, 240, 255, 255}, .round = CornerRadii::all(5), .borderColor = monitorBorder, .borderThickness = 2}};
    styles[StyleId::MonitorLarge] = {.normal = {.color = {0, 0, 0, 255}, .round = CornerRadii::all(5), .borderColor = monitorBorder, .borderThickness = 2}, .tint = true};
    styles[StyleId::MonitorValue] = {.normal = {.color = {0, 0, 0, 255}, .round = CornerRadii::all(5)}, .tint = true};
    styles[StyleId::MonitorListBar] = {.normal = {.color = {255, 255, 255, 255}}};
    styles[StyleId::MonitorListItem] = {
        .normal = {.color = {252, 102, 44, 255}, .round = CornerRadii::all(3), .borderColor = {0, 0, 0, 38}, .borderThickness = 2},
        .focused = {.color = {255, 128, 72, 255}, .round = CornerRadii::all(3), .borderColor = {0, 0, 0, 38}, .borderThickness = 2},
        .pressed = {.color = {214, 84, 28, 255}, .round = CornerRadii::all(3), .borderColor = {0, 0, 0, 38}, .borderThickness = 2},
        .has = StateFlag::Pressed | StateFlag::Focused};
    styles[StyleId::MonitorSliderTrack] = {.normal = {.color = {239, 239, 239, 255}, .round = CornerRadii::all(3), .borderColor = {178, 178, 178, 255}, .borderThickness = 2}};
    styles[StyleId::MonitorSliderHandle] = {.normal = {.color = {0, 115, 252, 255}, .round = CornerRadii::all(15), .borderColor = {255, 255, 255, 255}, .borderThickness = 2}};

#ifdef __PLAYDATE__
    loadPlaydateTheme();
#endif
}

#ifdef __PLAYDATE__
static void loadPlaydateTheme() {
    constexpr Color black = {0, 0, 0, 255};
    constexpr Color white = {255, 255, 255, 255};
    constexpr Color clear = {0, 0, 0, 0};

    Palette &p = Theme::palette;
    p.text = p.textMuted = p.textError = p.textRecording = p.textReplaying = p.textHint = p.textFieldHint = p.accent = white;
    p.textOnCard = p.textOnCardBody = p.textOnCardSecondary = p.textOnCardMuted = p.textOnCardHeading = p.textOnKey = black;
    p.background = p.page = p.pagePanel = p.panel = black;
    p.card = p.banner = white;
    p.scrim = {0, 0, 0, 128}; // the renderer dithers transparency
    p.scrimLight = {0, 0, 0, 96};
    p.scrollbar = white;
    p.selection = {128, 128, 128, 255};
    p.monochrome = true;

    const auto outlined = [&](CornerRadii round, uint8_t border = 2) {
        return Style{
            .normal = {.color = black, .textColor = white, .round = round, .borderColor = white, .borderThickness = border},
            .focused = {.color = white, .textColor = black, .round = round, .borderColor = white, .borderThickness = border},
            .pressed = {.color = white, .textColor = black, .round = round, .borderColor = white, .borderThickness = border},
            .has = StateFlag::Pressed | StateFlag::Focused,
            .fadeMs = 0,
        };
    };
    const auto card = [&](CornerRadii round, uint8_t border) {
        return Style{
            .normal = {.color = white, .textColor = black, .round = round},
            .focused = {.color = black, .textColor = white, .round = round, .borderColor = white, .borderThickness = border},
            .pressed = {.color = black, .textColor = white, .round = round, .borderColor = white, .borderThickness = border},
            .has = StateFlag::Pressed | StateFlag::Focused,
            .fadeMs = 0,
        };
    };

    auto &s = Theme::styles;
    s[StyleId::Tab] = outlined(CornerRadii::bottom(6));
    s[StyleId::TabPressed] = {.normal = {.color = white, .textColor = black, .round = CornerRadii::bottom(6)}, .fadeMs = 0};
    s[StyleId::Button] = outlined(CornerRadii::all(4));
    s[StyleId::BannerButton] = outlined(CornerRadii::all(4));
    s[StyleId::Popover] = {.normal = {.color = black, .round = CornerRadii::all(8), .borderColor = white, .borderThickness = 2}, .fadeMs = 0};
    s[StyleId::TransparentButton] = outlined(CornerRadii::all(4), 0);
    s[StyleId::TransparentButton].normal = {.color = clear, .textColor = white, .round = CornerRadii::all(4)};
    s[StyleId::ProjectButton] = card(CornerRadii::all(4), 6);
    s[StyleId::PageButton] = card(CornerRadii::all(2), 4);

    s[StyleId::Toggle] = {.normal = {.color = black, .round = CornerRadii::all(8), .borderColor = white, .borderThickness = 2}, .fadeMs = 0};
    s[StyleId::TogglePressed] = {.normal = {.color = white, .round = CornerRadii::all(8), .borderColor = black, .borderThickness = 2}, .fadeMs = 0};

    s[StyleId::TextField] = {
        .normal = {.color = black, .round = CornerRadii::all(4), .borderColor = white, .borderThickness = 2},
        .focused = {.color = black, .round = CornerRadii::all(4), .borderColor = white, .borderThickness = 6},
        .has = StateFlag::Focused,
        .fadeMs = 0,
    };

    s[StyleId::AskBox] = {.normal = {.color = white, .round = CornerRadii::all(4), .borderColor = black, .borderThickness = 2}, .fadeMs = 0};
    s[StyleId::AskTextInput] = {
        .normal = {.color = white, .round = CornerRadii::all(4), .borderColor = black, .borderThickness = 2},
        .focused = {.color = white, .round = CornerRadii::all(4), .borderColor = black, .borderThickness = 6},
        .has = StateFlag::Focused,
        .fadeMs = 0,
    };
    s[StyleId::AskConfirm] = {
        .normal = {.color = black, .round = CornerRadii::all(4), .borderColor = black, .borderThickness = 2},
        .focused = {.color = white, .textColor = black, .round = CornerRadii::all(4), .borderColor = black, .borderThickness = 6},
        .pressed = {.color = white, .textColor = black, .round = CornerRadii::all(4), .borderColor = black, .borderThickness = 6},
        .has = StateFlag::Pressed | StateFlag::Focused,
        .fadeMs = 0,
    };

    s[StyleId::KeyboardBackground] = {.normal = {.color = black}};
    s[StyleId::KeyboardKey] = card(CornerRadii::all(2), 2);

    for (Style &style : s)
        style.borderInside = true;
}
#endif

} // namespace UI
