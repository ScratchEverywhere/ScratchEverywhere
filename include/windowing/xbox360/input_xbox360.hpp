#pragma once
#include <gamepad_config.hpp>
#include <input.hpp>
class InputDeviceXbox360 final : public InputDevice {
    bool textInputActive_ = false;
    std::string textInputHint_;

  public:
    InputDeviceXbox360() {
        setControllerType(ControllerType::Xbox);
        GamepadConfig::setBackendSupported(true);
    }
    std::array<int, 2> getTouchPosition() override { return {0, 0}; }
    bool hasConnectedGamepad() override;
    void getInput() override;
    void startTextInput(const std::string &hintText = "", bool numberKeyboard = false) override;
    bool isTextInputActive() override;
    void endTextInput() override;
    std::string openSoftwareKeyboard(const char *hintText) override;
};
