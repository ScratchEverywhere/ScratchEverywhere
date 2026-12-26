#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <runtime/save_state.hpp>
#include <string>

class SE_EXPORT SaveStateManagerMenu : public SettingsMenu {
  private:
    std::string confirmDeletePath;

  public:
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::GlobalSettingsMenu; }
    Presentation presentation() const override { return Presentation::Push; }
};
