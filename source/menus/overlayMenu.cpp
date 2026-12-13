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

struct Slot {
    size_t column, row;
};

Slot slotOf(Overlay::Module module) {
    const Overlay::Side side = Overlay::placement(module).side;
    size_t row = 0;
    for (const Overlay::Module other : Overlay::order()) {
        if (other == module) break;
        if (Overlay::placement(other).side == side) row++;
    }
    return {side == Overlay::Side::Right ? size_t(1) : size_t(0), row};
}

uint16_t rowId(Overlay::Module module) { return static_cast<uint16_t>(0xE000 + static_cast<uint16_t>(module)); }
uint16_t columnId(Overlay::Side side) { return static_cast<uint16_t>(0xE0F0 + (side == Overlay::Side::Right ? 1 : 0)); }

} // namespace

OverlayMenu::OverlayMenu() : frameTimer(true, true) {
    Overlay::load();
    for (size_t i = 0; i < N; i++) {
        const Slot slot = slotOf(static_cast<Overlay::Module>(i));
        lastCol[i] = slot.column;
        lastRow[i] = slot.row;
    }
}

OverlayMenu::~OverlayMenu() {
}

void OverlayMenu::reordered() {
    for (size_t i = 0; i < N; i++) {
        const Slot slot = slotOf(static_cast<Overlay::Module>(i));
        shiftCol[i] += static_cast<float>(lastCol[i]) - static_cast<float>(slot.column);
        shiftRow[i] += static_cast<float>(lastRow[i]) - static_cast<float>(slot.row);
        lastCol[i] = slot.column;
        lastRow[i] = slot.row;
    }
}

void OverlayMenu::measure(UI::Builder &b) {
    if (!MenuManager::elements || b.scale <= 0) return;
    float leftX = 0, rightX = 0, rowH = 0;
    bool haveLeft = false, haveRight = false, haveRow = false;
    for (uint16_t i = 0; i < MenuManager::elements->count; i++) {
        const UI::Element &e = MenuManager::elements->elements[i];
        if (e.id == columnId(Overlay::Side::Left)) {
            leftX = e.rect.x;
            haveLeft = true;
        } else if (e.id == columnId(Overlay::Side::Right)) {
            rightX = e.rect.x;
            haveRight = true;
        } else if (!haveRow && e.id >= 0xE000 && e.id < 0xE000 + N) {
            rowH = e.rect.h;
            haveRow = true;
        }
    }
    if (haveLeft && haveRight) columnStride = std::fabs(rightX - leftX) / b.scale;
    if (haveRow) rowStride = rowH / b.scale + ROW_GAP;
}

void OverlayMenu::callback(UI::Builder &b) {
    const double dt = std::min(frameTimer.getTimeMsDouble(), 100.0) / 1000.0;
    frameTimer.start();
    measure(b);
    const float ease = std::min(1.0f, static_cast<float>(dt) * 14.0f);
    for (size_t i = 0; i < N; i++) {
        if (shiftCol[i] == 0.0f && shiftRow[i] == 0.0f) continue;
        shiftCol[i] -= shiftCol[i] * ease;
        shiftRow[i] -= shiftRow[i] * ease;
        if (std::fabs(shiftCol[i]) < 0.01f) shiftCol[i] = 0.0f;
        if (std::fabs(shiftRow[i]) < 0.01f) shiftRow[i] = 0.0f;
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
                  b.image({.imagePath = down ? "gfx/menu/chevron-down.svg" : "gfx/menu/chevron-up.svg", .fitSize = 24, .hAlign = UI::Align::Center});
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
                  .color = {86, 54, 83, 255},
                  .id = rowId(module),
                  .shiftX = static_cast<int16_t>(std::lround(shiftCol[index] * columnStride)),
                  .shiftY = static_cast<int16_t>(std::lround(shiftRow[index] * rowStride)),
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
                                b.text({.translation = std::string("ui.overlay.module.") + Overlay::key(module), .color = {255, 255, 255, 255}});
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
                  b.text({.translation = side == Overlay::Side::Right ? "ui.overlay.right" : "ui.overlay.left", .fontId = 1, .scale = 0.8, .color = {255, 255, 255, 255}});
                  for (const Overlay::Module module : Overlay::order())
                      if (Overlay::placement(module).side == side) buildRow(b, module);
              });
}

void OverlayMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.translation = "ui.settings.overlay", .scale = 1.15, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                  button(b, "ui.action.back", [] { MenuManager::changeMenu(MenuId::GlobalSettingsMenu); });

                  b.element({.flags = UI::Flag::ScrollY,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::UpDown,
                             .childGap = 10,
                             .hAlign = UI::Align::Start,
                             .id = 0xF027},
                            [&] {
                                b.text({.translation = "ui.overlay.hint", .fontId = 1, .scale = 0.8, .color = {220, 220, 220, 255}, .hAlign = UI::Align::Center});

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
