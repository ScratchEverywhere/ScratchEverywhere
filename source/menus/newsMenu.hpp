#pragma once
#include "menuManager.hpp"
#include <functional>
#include <string>

namespace NewsUI {
void updateBanner(UI::Builder &b);
void chevronButton(UI::Builder &b, bool down, const std::string &label, std::function<void()> onClick);
} // namespace NewsUI

class SE_EXPORT NewsMenu : public Menu {
  public:
    NewsMenu();
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    int slideIndex() const override { return 2; }
    MenuId parentTab() const override { return MenuId::MainMenu; }
};

class SE_EXPORT NewsPostMenu : public Menu {
  public:
    NewsPostMenu();
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    int slideIndex() const override { return 0; }
    MenuId parentTab() const override { return MenuId::MainMenu; }
};
