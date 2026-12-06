#pragma once
#include <input.hpp>
#include <se_export.hpp>

class SE_EXPORT InputDevice_Cocoa : public InputDevice {
  public:
    InputDevice_Cocoa();
    ~InputDevice_Cocoa() override;

    std::array<int, 2> getTouchPosition() override;

    void getInput() override;
};
