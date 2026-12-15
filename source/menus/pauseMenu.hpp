#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <replay.hpp>
#include <timer.hpp>

class SE_EXPORT PauseMenu : public SettingsMenu {
  private:
    static constexpr int SIDEBAR_WIDTH = 300;
    static constexpr uint32_t SLIDE_MS = 250;
    static constexpr uint16_t SIDEBAR_SCROLL_ID = 0xF030;
    std::map<std::string, std::string> gameControls;
    Timer slideTimer{false};
    bool slideStarted = false;
    bool slideDone = false;
    bool stepped = false;
    void replayControls(UI::Builder &b, const Replay::Status &status);
    void pauseToggle(UI::Builder &b, const std::string &name, bool &value);

  public:
    bool shouldUnpause = false;
    PauseMenu();
    ~PauseMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
};
