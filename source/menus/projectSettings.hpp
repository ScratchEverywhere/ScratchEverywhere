#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <se_json.hpp>
#include <translation.hpp>

class SE_EXPORT ProjectSettingsMenu : public SettingsMenu {
  private:
    std::string projectPath;
    std::string fileSize;
    bool hasUnpackedCopy = false;
    bool hasCachedIcon = false;
    bool editingDefaults = false;
    sejson::Mut userDefaults;

    void saveDefaults();
    void goBack();
    void launch(bool unpackDefault);
    bool unpackByDefault() const;
    bool fallbackBool(const std::string &key, bool builtIn);
    std::string fallbackString(const std::string &key, const std::string &builtIn);

  public:
    ProjectSettingsMenu(const std::string &projectPath);
    ProjectSettingsMenu();
    static void play(const std::string &projectPath);
    ~ProjectSettingsMenu() override;
    void info(UI::Builder &b, const std::string &text);
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return editingDefaults ? MenuId::GlobalSettingsMenu : MenuId::ProjectMenu; }
    Presentation presentation() const override { return Presentation::Sheet; }
};
