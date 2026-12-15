#include "languageMenu.hpp"
#include "memoryWarning.hpp"
#include "menuManager.hpp"
#include "translation.hpp"

LanguageMenu::LanguageMenu() {
    languages = TranslationManager::getLanguages();
}

LanguageMenu::~LanguageMenu() {
}

void LanguageMenu::callback(UI::Builder &b) {
    if (MenuManager::canChangeTabs && MenuManager::backPressed()) MenuManager::changeMenu(MenuId::GlobalSettingsMenu);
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
                  b.text({.translation = "ui.settings.language", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  if (MenuManager::canChangeTabs) button(b, "ui.action.back", [] { MenuManager::changeMenu(MenuId::GlobalSettingsMenu); });

                  b.element({
                                .flags = UI::Flag::ScrollY,
                                .w = UI::Size::grow(),
                                .h = UI::Size::grow(),
                                .childDirection = UI::ChildDir::UpDown,
                                .childGap = 20,
                                .hAlign = UI::Align::Start,
                                .id = 0xF021},
                            [&] {
                                for (auto &lang : languages) {
                                    button(b, lang.name, [&] {
                                        sejson::Mut &json = reinterpret_cast<GlobalSettingsMenu *>(MenuManager::loadedMenus[MenuId::GlobalSettingsMenu].get())->json;

#if !defined(__PC__) && !defined(__3DS__) && !defined(__NDS__) && !defined(VITA) && !defined(__PSP__) && !defined(__PLAYDATE__)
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
                                        MemoryWarning::languageChanged();
                                        json["Language"] = lang.key;
                                        return;
                                    });
                                }
                            });
              });
}
