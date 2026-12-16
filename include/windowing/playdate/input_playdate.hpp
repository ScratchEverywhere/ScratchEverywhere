#pragma once
#include <input.hpp>
#include <se_export.hpp>

class SE_EXPORT InputDevice_Playdate : public InputDevice {
  public:
    InputDevice_Playdate();
    ~InputDevice_Playdate() override;

    std::array<int, 2> getTouchPosition() override;

    bool hasConnectedGamepad() override;

    void getInput() override;
    bool supportsSampling() const override;

    void startTextInput(const std::string &hintText = "", bool numberKeyboard = false) override;
    bool isTextInputActive() override;
    void endTextInput() override;
};
