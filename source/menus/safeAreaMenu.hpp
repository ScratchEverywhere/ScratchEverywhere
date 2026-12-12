#pragma once
#include "settingsMenu.hpp"
#include "ui.hpp"

class SE_EXPORT SafeAreaMenu : public SettingsMenu {
  private:
    float safeArea = 1.0f;

  public:
    SafeAreaMenu();
    ~SafeAreaMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
};