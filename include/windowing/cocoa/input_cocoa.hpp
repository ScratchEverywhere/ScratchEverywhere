#pragma once
#include <input.hpp>
#include <se_export.hpp>
#include <set>
#include <string>

struct CocoaInputState {
    std::set<std::string> heldKeys;
    bool leftDown = false;
    bool middleDown = false;
    bool rightDown = false;
    bool textInputActive = false;

    float scrollRemainder = 0.0f;

    void releaseAll() {
        heldKeys.clear();
        leftDown = middleDown = rightDown = false;
    }
};

CocoaInputState &cocoaInputState();

class SE_EXPORT InputDevice_Cocoa : public InputDevice {
  public:
    InputDevice_Cocoa();
    ~InputDevice_Cocoa() override;

    std::array<int, 2> getTouchPosition() override;

    void getInput() override;
    bool supportsSampling() const override;
    bool hasConnectedGamepad() override;

    void setClipboardText(const std::string &text) override;
    bool getClipboardText(std::string &out) override;

    void startTextInput(const std::string &hintText = "", bool numberKeyboard = false) override;
    bool isTextInputActive() override;
    void endTextInput() override;
};
