#pragma once
#include "menuManager.hpp"

class SE_EXPORT DownloadMenu : public Menu {
  public:
    void build(UI::Builder &b) override;
};
