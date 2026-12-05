#include "languageMenu.hpp"
#include "menuManager.hpp"
#include "translation.hpp"

LanguageMenu::LanguageMenu() {
    languages = TranslationManager::getLanguages();
}

LanguageMenu::~LanguageMenu() {
}

void LanguageMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.text = TranslationManager::getTranslation("ui.settings.language"), .scale = 1.15, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});

                  b.element({
                                .flags = UI::Flag::ScrollY,
                                .w = UI::Size::grow(),
                                .h = UI::Size::grow(),
                                .childDirection = UI::ChildDir::UpDown,
                                .childGap = 20,
                                .hAlign = UI::Align::Start,
                            },
                            [&] {
                                for (auto &lang : languages) {
                                    button(b, lang.name, [&] {
                                        nlohmann::json &json = reinterpret_cast<GlobalSettingsMenu *>(MenuManager::loadedMenus[MenuId::GlobalSettingsMenu].get())->json;

#if !defined(__PC__) && !defined(__3DS__) && !defined(__NDS__) && !defined(VITA) && !defined(__PSP__)
                                        const bool safeareaMenuEnabled = true;
#else
                                        const bool safeareaMenuEnabled = false;
#endif

                                        if (json.empty()) {
                                            if (safeareaMenuEnabled)
                                                MenuManager::changeMenu(MenuId::SafeAreaMenu);
                                            else {
                                                MenuManager::canChangeTabs = true;
                                                MenuManager::changeMenu(MenuId::MainMenu);
                                            }
                                        } else {
                                            MenuManager::canChangeTabs = true;
                                            MenuManager::changeMenu(MenuId::GlobalSettingsMenu);
                                        }
                                        TranslationManager::loadLanguage(lang.key);
                                        json["Language"] = lang.key;
                                        return;
                                    });
                                }
                            });
              });
}