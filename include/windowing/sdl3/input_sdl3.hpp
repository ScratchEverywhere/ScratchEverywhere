#include <renderer.hpp>
#include <se_export.hpp>

#if defined(__PSP__)
#define SDL3_NO_TEXT_INPUT
#endif

class SE_EXPORT InputDevice_SDL3 : public InputDevice {
  public:
    InputDevice_SDL3();
    ~InputDevice_SDL3() override;

    std::array<int, 2> getTouchPosition() override;

    std::vector<InputTouch> getTouches() override;

    bool hasConnectedGamepad() override;

    void getInput() override;
    bool supportsSampling() const override;

    void setClipboardText(const std::string &text) override;
    bool getClipboardText(std::string &out) override;

    void startTextInput(const std::string &hintText = "", bool numberKeyboard = false) override;
    bool isTextInputActive() override;
    void endTextInput() override;
};