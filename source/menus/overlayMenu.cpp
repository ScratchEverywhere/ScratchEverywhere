#include "overlayMenu.hpp"
#include "menuManager.hpp"
#include <algorithm>
#include <cmath>
#include <translation.hpp>

namespace {

constexpr uint8_t ROW_GAP = 10;

const char *modeKey(Overlay::Mode mode) {
    switch (mode) {
    case Overlay::Mode::Always:
        return "ui.overlay.mode.always";
    case Overlay::Mode::DebugOnly:
        return "ui.overlay.mode.debug";
    default:
        return "ui.overlay.mode.never";
    }
}

Overlay::Mode nextMode(Overlay::Mode mode) {
    switch (mode) {
    case Overlay::Mode::Never:
        return Overlay::Mode::Always;
    case Overlay::Mode::Always:
        return Overlay::Mode::DebugOnly;
    default:
        return Overlay::Mode::Never;
    }
}

size_t columnOf(Overlay::Module module) { return Overlay::placement(module).side == Overlay::Side::Right ? 1 : 0; }

uint16_t rowId(Overlay::Module module) { return static_cast<uint16_t>(0xE000 + static_cast<uint16_t>(module)); }
uint16_t columnId(Overlay::Side side) { return static_cast<uint16_t>(0xE0F0 + (side == Overlay::Side::Right ? 1 : 0)); }

} // namespace

OverlayMenu::OverlayMenu() : frameTimer(true, true) {
    Overlay::load();
    height.fill(100.0f);
    for (size_t i = 0; i < N; i++) {
        lastCol[i] = columnOf(static_cast<Overlay::Module>(i));
        lastY[i] = slotY(static_cast<Overlay::Module>(i));
    }
}

float OverlayMenu::slotY(Overlay::Module module) const {
    const size_t column = columnOf(module);
    float y = 0;
    for (const Overlay::Module other : Overlay::order()) {
        if (other == module) break;
        if (columnOf(other) == column) y += height[static_cast<size_t>(other)] + ROW_GAP;
    }
    return y;
}

OverlayMenu::~OverlayMenu() {
}

void OverlayMenu::reordered() {
    for (size_t i = 0; i < N; i++) {
        const auto module = static_cast<Overlay::Module>(i);
        const size_t column = columnOf(module);
        const float y = slotY(module);
        shiftCol[i] += static_cast<float>(lastCol[i]) - static_cast<float>(column);
        shiftY[i] += lastY[i] - y;
        lastCol[i] = column;
        lastY[i] = y;
    }
}

void OverlayMenu::measure(UI::Builder &b) {
    if (!MenuManager::elements || b.scale <= 0) return;
    float leftX = 0, rightX = 0;
    bool haveLeft = false, haveRight = false;
    for (uint16_t i = 0; i < MenuManager::elements->count; i++) {
        const UI::Element &e = MenuManager::elements->elements[i];
        if (e.id == columnId(Overlay::Side::Left)) {
            leftX = e.rect.x;
            haveLeft = true;
        } else if (e.id == columnId(Overlay::Side::Right)) {
            rightX = e.rect.x;
            haveRight = true;
        } else if (e.id >= 0xE000 && e.id < 0xE000 + N) {
            height[e.id - 0xE000] = e.rect.h / b.scale;
        }
    }
    if (haveLeft && haveRight) columnStride = std::fabs(rightX - leftX) / b.scale;
    for (size_t i = 0; i < N; i++)
        lastY[i] = slotY(static_cast<Overlay::Module>(i));
}

void OverlayMenu::callback(UI::Builder &b) {
    const double dt = std::min(frameTimer.getTimeMsDouble(), 100.0) / 1000.0;
    frameTimer.start();
    measure(b);
    const float ease = std::min(1.0f, static_cast<float>(dt) * 14.0f);
    for (size_t i = 0; i < N; i++) {
        if (shiftCol[i] == 0.0f && shiftY[i] == 0.0f) continue;
        shiftCol[i] -= shiftCol[i] * ease;
        shiftY[i] -= shiftY[i] * ease;
        if (std::fabs(shiftCol[i]) < 0.01f) shiftCol[i] = 0.0f;
        if (std::fabs(shiftY[i]) < 0.5f) shiftY[i] = 0.0f;
        b.dirty = true;
    }
    if (MenuManager::backPressed()) MenuManager::changeMenu(MenuId::GlobalSettingsMenu);
}

void OverlayMenu::arrow(UI::Builder &b, bool down, Overlay::Module module) {
    b.element({.flags = UI::Flag::Focusable,
               .w = UI::Size::fit(),
               .h = UI::Size::fit(),
               .padding = UI::Padding::all(8),
               .hAlign = UI::Align::Center,
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::Button,
               .onClick = [this, &b, down, module] {
                   if (Overlay::shift(module, down ? 1 : -1)) {
                       Overlay::save();
                       reordered();
                   }
                   b.dirty = true;
               }},
              [&] {
                  b.image({.imagePath = down ? "gfx/menu/chevron-down.svg" : "gfx/menu/chevron-up.svg", .fitSize = 24, .hAlign = UI::Align::Center, .anim = {}, .mono = true});
              });
}

void OverlayMenu::buildRow(UI::Builder &b, Overlay::Module module) {
    const size_t index = static_cast<size_t>(module);
    Overlay::Placement &place = Overlay::placement(module);

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .childDirection = UI::ChildDir::UpDown,
                  .childGap = 6,
                  .padding = UI::Padding::all(8),
                  .color = UI::Theme::palette.panel,
                  .id = rowId(module),
                  .shiftX = static_cast<int16_t>(std::lround(shiftCol[index] * columnStride)),
                  .shiftY = static_cast<int16_t>(std::lround(shiftY[index])),
              },
              [&] {
                  b.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::fit(),
                                .childDirection = UI::ChildDir::LeftRight,
                                .childGap = 6,
                                .vAlign = UI::Align::Center,
                            },
                            [&] {
                                b.text({.translation = std::string("ui.overlay.module.") + Overlay::key(module), .color = UI::Theme::palette.text});
                                b.element({.w = UI::Size::grow(), .h = UI::Size::fixed(1)});
                                arrow(b, false, module);
                                arrow(b, true, module);
                            });
                  b.element({
                                .w = UI::Size::fit(),
                                .h = UI::Size::fit(),
                                .childDirection = UI::ChildDir::LeftRight,
                                .childGap = 6,
                                .vAlign = UI::Align::Center,
                            },
                            [&] {
                                button(b, modeKey(place.mode), [module] {
                                    Overlay::Placement &p = Overlay::placement(module);
                                    p.mode = nextMode(p.mode);
                                    Overlay::save();
                                });
                                button(b, place.side == Overlay::Side::Right ? "ui.overlay.moveLeft" : "ui.overlay.moveRight", [this, module] {
                                    Overlay::Placement &p = Overlay::placement(module);
                                    p.side = p.side == Overlay::Side::Right ? Overlay::Side::Left : Overlay::Side::Right;
                                    Overlay::save();
                                    reordered();
                                });
                            });
                  if (module == Overlay::Module::FPS)
                      flagToggle(b, "overlay.fpsAdvanced", "ui.overlay.option.fpsAdvanced", Overlay::options().fpsAdvanced, [](bool value) {
                          Overlay::options().fpsAdvanced = value;
                          Overlay::save();
                      });
                  if (module == Overlay::Module::Memory)
                      flagToggle(b, "overlay.memoryBar", "ui.overlay.option.memoryBar", Overlay::options().memoryBar, [](bool value) {
                          Overlay::options().memoryBar = value;
                          Overlay::save();
                      });
              });
}

void OverlayMenu::buildColumn(UI::Builder &b, Overlay::Side side) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .childDirection = UI::ChildDir::UpDown,
                  .childGap = ROW_GAP,
                  .id = columnId(side),
              },
              [&] {
                  b.text({.translation = side == Overlay::Side::Right ? "ui.overlay.right" : "ui.overlay.left", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.text});
                  for (const Overlay::Module module : Overlay::order())
                      if (Overlay::placement(module).side == side) buildRow(b, module);
              });
}

void OverlayMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 5},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.translation = "ui.settings.overlay", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  button(b, "ui.action.back", [] { MenuManager::changeMenu(MenuId::GlobalSettingsMenu); });

                  b.element({.flags = UI::Flag::ScrollY,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::UpDown,
                             .childGap = 10,
                             .hAlign = UI::Align::Start,
                             .id = 0xF027},
                            [&] {
                                b.text({.translation = "ui.overlay.hint", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textMuted, .hAlign = UI::Align::Center});

                                b.element({.w = UI::Size::grow(), .h = UI::Size::fit(), .childDirection = UI::ChildDir::LeftRight, .childGap = 10},
                                          [&] {
                                              buildColumn(b, Overlay::Side::Left);
                                              buildColumn(b, Overlay::Side::Right);
                                          });

                                button(b, "ui.overlay.reset", [this] {
                                    Overlay::resetLayout();
                                    Overlay::save();
                                    reordered();
                                });
                            });
              });
}
