#include "newsMenu.hpp"
#include "menuManager.hpp"
#include "news.hpp"
#include <translation.hpp>

void NewsUI::updateBanner(UI::Builder &b) {
    const News::Item *update = News::availableUpdate();
    if (!update) return;
    b.element({.w = UI::Size::fixed(300),
               .childDirection = UI::ChildDir::UpDown,
               .childGap = 2,
               .padding = UI::Padding::axis(8, 10),
               .hAlign = UI::Align::Center,
               .color = {255, 222, 120, 255}},
              [&] {
                  b.text({.text = TranslationManager::getTranslation("ui.menu.updateAvailable") + " " + update->version, .fontId = 1, .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                  b.text({.text = update->title, .fontId = 1, .scale = 0.75f, .color = {60, 60, 60, 255}, .hAlign = UI::Align::Center});
              });
}

void NewsUI::chevronButton(UI::Builder &b, bool down, const std::string &label, std::function<void()> onClick) {
    constexpr UI::Color accent = {218, 144, 226, 255};
    b.element({.flags = UI::Flag::Focusable,
               .childDirection = UI::ChildDir::UpDown,
               .childGap = 2,
               .padding = UI::Padding::axis(6, 12),
               .hAlign = UI::Align::Center,
               .style = UI::StyleId::TransparentButton,
               .onClick = std::move(onClick)},
              [&] {
#if defined(ENABLE_SVG) && !defined(__NDS__)
                  if (!down) b.text({.text = label, .fontId = 1, .scale = 0.8f, .color = accent, .hAlign = UI::Align::Center});
                  b.image({.imagePath = down ? "gfx/menu/chevron-down.svg" : "gfx/menu/chevron-up.svg", .fitSize = 32, .hAlign = UI::Align::Center});
                  if (down) b.text({.text = label, .fontId = 1, .scale = 0.8f, .color = accent, .hAlign = UI::Align::Center});
#else
                  b.text({.text = (down ? "v " : "^ ") + label, .fontId = 1, .scale = 0.8f, .color = accent, .hAlign = UI::Align::Center});
#endif
              });
}

NewsMenu::NewsMenu() {
    MenuManager::canChangeTabs = true;
}

void NewsMenu::callback(UI::Builder &b) {
    if (News::tick()) b.dirty = true;
}

void NewsMenu::build(UI::Builder &b) {
    b.element({
                  .flags = UI::Flag::ScrollY,
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childDirection = UI::ChildDir::UpDown,
                  .childGap = 10,
                  .padding = UI::Padding::all(20),
                  .hAlign = UI::Align::Center,
                  .id = 0xF011,
              },
              [&] {
                  NewsUI::chevronButton(b, false, TranslationManager::getTranslation("ui.action.back"), [] {
                      MenuManager::changeMenu(MenuId::MainMenu);
                  });
                  b.text({.translation = "ui.menu.news", .fontId = 0, .scale = 0.9f, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                  NewsUI::updateBanner(b);
                  b.element({.flags = UI::Flag::EqualRowHeight,
                             .w = UI::Size::grow(),
                             .h = UI::Size::fit(),
                             .childDirection = UI::ChildDir::Grid,
                             .childGap = 20,
                             .padding = {8, 8, 12, 12},
                             .hAlign = UI::Align::Center,
                             .vAlign = UI::Align::Start},
                            [&] {
                                for (const News::Item &item : News::items()) {
                                    b.element({.w = UI::Size::fixed(300),
                                               .childDirection = UI::ChildDir::UpDown,
                                               .childGap = 3,
                                               .padding = UI::Padding::axis(8, 10),
                                               .color = {225, 225, 235, 255},
                                               .style = UI::StyleId::ProjectButton},
                                              [&] {
                                                  b.text({.text = item.title, .fontId = 1, .color = {0, 0, 0, 255}});
                                                  b.text({.text = item.date, .fontId = 1, .scale = 0.7f, .color = {90, 90, 100, 255}});
                                                  b.text({.text = item.summary, .fontId = 1, .scale = 0.75f, .color = {40, 40, 50, 255}});
                                              });
                                }
                            });
              });
}
