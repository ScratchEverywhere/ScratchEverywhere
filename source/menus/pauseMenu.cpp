#include "pauseMenu.hpp"
#include "menuManager.hpp"
#include "translation.hpp"
#include <audiostack.hpp>
#include <runtime.hpp>

PauseMenu::PauseMenu() {
    Scratch::freeUnusedCostumeImages();
    MenuManager::canChangeTabs = false;
    gameControls = Input::inputControls;
    Input::applyControls();

    Mixer::setAllStreamsPaused(true);
}

PauseMenu::~PauseMenu() {
    Input::inputControls = std::move(gameControls);
    Mixer::setAllStreamsPaused(false);
}

void PauseMenu::pauseToggle(UI::Builder &b, const std::string &name, bool &value) {
    b.element({.flags = UI::Flag::Focusable,
               .w = UI::Size::grow(),
               .h = UI::Size::fit(),
               .childDirection = UI::ChildDir::LeftRight,
               .childGap = 5,
               .padding = UI::Padding::axis(5, 5),
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::TransparentButton,
               .onClick = [&value, &b] {
                   value = !value;
                   b.dirty = true;
               }},
              [&] {
                  b.element({
                      .w = UI::Size::fixed(48),
                      .h = UI::Size::fixed(32),
                      .style = value ? UI::StyleId::TogglePressed : UI::StyleId::Toggle,
                      .id = static_cast<uint16_t>(0x8000 | (std::hash<std::string>{}(name) & 0x7FFF)),
                  });
                  b.text({.text = TranslationManager::getTranslation(name),
                          .color = {255, 255, 255, 255},
                          .hAlign = UI::Align::Start});
              });
}

void PauseMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childDirection = UI::ChildDir::LeftRight,
              },
              [&] {
                  b.element({
                                .w = UI::Size::fixed(SIDEBAR_WIDTH),
                                .h = UI::Size::grow(),
                                .childDirection = UI::ChildDir::UpDown,
                                .childGap = 15,
                                .padding = {10, 10, 15, 0},
                                .hAlign = UI::Align::Center,
                                .color = {118, 75, 114, 240},
                            },
                            [&] {
                                b.text({.text = TranslationManager::getTranslation("ui.menu.paused"), .scale = 1.15, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});

                                b.element({
                                              .flags = UI::Flag::ScrollY,
                                              .w = UI::Size::grow(),
                                              .h = UI::Size::grow(),
                                              .childDirection = UI::ChildDir::UpDown,
                                              .childGap = 15,
                                          },
                                          [&] {
                                              button(
                                                  b, "ui.pause.unpause", [&] { shouldUnpause = true; }, true);
                                              button(
                                                  b, "ui.pause.flag", [&] {
                                                      Scratch::greenFlagClicked();
                                                      shouldUnpause = true;
                                                  },
                                                  true);
                                              button(
                                                  b, "ui.pause.stop", [&] {
                                                      Scratch::stopClicked();
                                                      shouldUnpause = true;
                                                  },
                                                  true);
                                              pauseToggle(b, "ui.pause.turbo", Scratch::turbo);
                                              button(
                                                  b, "ui.pause.exit", [&] {
                                                      Scratch::shouldStop = true;
                                                      shouldUnpause = true;
                                                  },
                                                  true);
                                          });
                            });

                  b.element({
                      .w = UI::Size::grow(),
                      .h = UI::Size::grow(),
                      .color = {0, 0, 0, 110},
                  });
              });
}
