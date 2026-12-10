#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <se_json.hpp>
#include <translation.hpp>

class SE_EXPORT LanguageMenu : public SettingsMenu {
  private:
    std::vector<TranslationManager::LanguageInfo> languages;

  public:
    LanguageMenu();
    ~LanguageMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::GlobalSettingsMenu; }
    Presentation presentation() const override { return Presentation::Sheet; }
};
