#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <array>
#include <overlay.hpp>
#include <timer.hpp>

class SE_EXPORT OverlayMenu : public SettingsMenu {
  private:
    static constexpr size_t N = Overlay::MODULE_COUNT;

    Timer frameTimer;
    std::array<float, N> shiftCol{}, shiftRow{};
    std::array<size_t, N> lastCol{}, lastRow{};
    float rowStride = 100.0f;
    float columnStride = 400.0f;

    void reordered();
    void measure(UI::Builder &b);
    void buildColumn(UI::Builder &b, Overlay::Side side);
    void buildRow(UI::Builder &b, Overlay::Module module);
    void arrow(UI::Builder &b, bool down, Overlay::Module module);

  public:
    OverlayMenu();
    ~OverlayMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::GlobalSettingsMenu; }
    Presentation presentation() const override { return Presentation::Sheet; }
};
