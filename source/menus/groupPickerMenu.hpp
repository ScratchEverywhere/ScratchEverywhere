#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"

class SE_EXPORT GroupPickerMenu : public SettingsMenu {
  private:
    std::string projectPath;
    std::string currentGroup;
    std::vector<std::string> groups;
    std::string error;

    void moveTo(const std::string &group);

  public:
    GroupPickerMenu(const std::string &projectPath);
    ~GroupPickerMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::ProjectSettingsMenu; }
};
