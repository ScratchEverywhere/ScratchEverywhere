#pragma once
#include "menuManager.hpp"

class SE_EXPORT MainMenu : public Menu {
  private:
    const std::string splash;
    const std::string version;

  public:
    MainMenu();
    ~MainMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    int slideIndex() const override { return 1; }
};
