#include "safeAreaMenu.hpp"
#include "menuManager.hpp"
#include "renderer.hpp"
#include "translation.hpp"
#include "types.hpp"

SafeAreaMenu::SafeAreaMenu() {
}

SafeAreaMenu::~SafeAreaMenu() {
}

void SafeAreaMenu::build(UI::Builder &b) {
    const int screenW = Render::getWidth();
    const int screenH = Render::getHeight();

    const int safeW = std::lround(screenW * safeArea);
    const int safeH = std::lround(screenH * safeArea);
    const int safeX = (screenW - safeW) / 2;
    const int safeY = (screenH - safeH) / 2;

    const float k = b.scale;
    auto unscale = [k](int px) { return static_cast<int>(std::lround(px / k)); };

    b.element({
                  .flags = UI::Flag::Floating,
                  .w = UI::Size::fixed(static_cast<uint16_t>(unscale(safeW))),
                  .h = UI::Size::fixed(static_cast<uint16_t>(unscale(safeH))),
                  .x = static_cast<int16_t>(unscale(safeX)),
                  .y = static_cast<int16_t>(unscale(safeY)),
                  .color = {0, 0, 0, 100},
              },
              [&] {
                  auto boxRow = [&]() -> void {
                      b.element({
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::fit(),
                                    .childDirection = UI::ChildDir::LeftRight,
                                },
                                [&] {
                                    b.element({
                                        .w = UI::Size::fixed(32),
                                        .h = UI::Size::fixed(32),
                                        .hAlign = UI::Align::Start,
                                        .color = {0, 52, 252, 255},
                                    });
                                    b.element({
                                        .w = UI::Size::grow(),
                                        .h = UI::Size::fixed(32),
                                    });
                                    b.element({
                                        .w = UI::Size::fixed(32),
                                        .h = UI::Size::fixed(32),
                                        .hAlign = UI::Align::Start,
                                        .color = {0, 52, 252, 255},
                                    });
                                });
                  };
                  boxRow();
                  b.element({
                      .w = UI::Size::grow(),
                      .h = UI::Size::grow(),
                  });
                  boxRow();
              });

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
              },
              [&] {
                  b.text({.text = TranslationManager::getTranslation("ui.settings.safeArea"), .scale = 1.15, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});

                  b.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::grow(),
                                .childGap = 5,
                                .padding = UI::Padding::axis(5, 0),
                                .hAlign = UI::Align::Center,
                                .vAlign = UI::Align::Center,
                            },
                            [&] {
                                b.text({
                                    .text = TranslationManager::getTranslation("ui.safeArea.directions"),
                                    .scale = 1.0,
                                    .color = {255, 255, 255, 255},
                                    .hAlign = UI::Align::Center,
                                });
                                b.text({
                                    .text = std::to_string(static_cast<int>(safeArea * 100)) + "%",
                                    .scale = 1.0,
                                    .color = {255, 255, 255, 255},
                                    .hAlign = UI::Align::Center,
                                });

                                button(b, "ui.action.apply", [&] {
                                    nlohmann::json &json = reinterpret_cast<GlobalSettingsMenu *>(MenuManager::loadedMenus[MenuId::GlobalSettingsMenu].get())->json;
                                    MenuManager::canChangeTabs = true;
                                    MenuManager::changeMenu(MenuId::MainMenu);

                                    b.setSafeArea(safeArea, Render::getWidth(), Render::getHeight());
                                    json["SafeArea"] = safeArea;
                                    return;
                                });
                            });
              });
}

void SafeAreaMenu::callback(UI::Builder &b) {
    auto pressed = [&](const std::string &button) -> bool {
        return Input::keyHeldDuration[button] == 1 || Input::keyHeldDuration[button] > 30;
    };

    if (pressed("left arrow") || pressed("g") || pressed("down arrow") || pressed("h")) {
        safeArea = std::max(safeArea - 0.01f, 0.5f);
        b.dirty = true;
    }

    if (pressed("right arrow") || pressed("j") || pressed("up arrow") || pressed("u")) {
        safeArea = std::min(safeArea + 0.01f, 1.0f);
        b.dirty = true;
    }
}