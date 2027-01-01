#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <functional>
#include <replay.hpp>

class SE_EXPORT ReplaysMenu : public SettingsMenu {
  private:
    std::string projectPath;
    std::function<void()> launch;
    std::vector<Replay::Recording> recordings;
    int confirmDelete = -1;
    bool launched = false;

    void refresh();
    void goBack();
    void play(const Replay::Recording &recording);
    void rename(size_t index);
    void buildEntry(UI::Builder &b, size_t index);

  public:
    ReplaysMenu(const std::string &projectPath, std::function<void()> launch);
    ~ReplaysMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::ProjectSettingsMenu; }
};
