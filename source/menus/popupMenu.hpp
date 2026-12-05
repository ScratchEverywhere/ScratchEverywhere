#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <se_export.hpp>
#include <string>

enum class PopupType : uint8_t {
    AcceptOrCancel,
    Acknowledgement,
    AllowDenyRemember,
};

class SE_EXPORT PopupMenu : public SettingsMenu {
  private:
    std::string text;
    PopupType type;

  public:
    // -1 = still waiting for an answer.
    // AcceptOrCancel: 1 accept, 0 cancel. Acknowledgement: 1.
    // AllowDenyRemember: 1 allow, 0 deny, 2 always allow.
    int accepted = -1;

    PopupMenu(PopupType type, const std::string &text);
    ~PopupMenu() override;
    void build(UI::Builder &b) override;
};