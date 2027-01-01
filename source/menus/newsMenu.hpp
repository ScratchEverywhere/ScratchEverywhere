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
    MenuId parent() const override { return MenuId::MainMenu; }
    Presentation presentation() const override { return Presentation::Push; }
};

class SE_EXPORT NewsPostMenu : public Menu {
  public:
    NewsPostMenu();
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::NewsMenu; }
    Presentation presentation() const override { return Presentation::Sheet; }
};
