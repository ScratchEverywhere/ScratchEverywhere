#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"

class SE_EXPORT ControlsMenu : public SettingsMenu {
  private:
    std::vector<std::string> controls;
    sejson::Mut &json;
    sejson::Mut originalControls;
    bool hadOriginalControls = false;
    std::string listeningControl;
    std::string projectPath;
    void loadControls();

  public:
    ControlsMenu(const std::string &projectPath, sejson::Mut &json);
    ~ControlsMenu() override;

    void buildNoControls(UI::Builder &b);
    void buildControls(UI::Builder &b);

    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::ProjectSettingsMenu; }
};