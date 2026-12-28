#include <renderer.hpp>
#include <se_export.hpp>

std::string win32ClipboardText(void *window);

class SE_EXPORT InputDevice_Win32 : public InputDevice {
  public:
    InputDevice_Win32();
    ~InputDevice_Win32() override;

    std::array<int, 2> getTouchPosition() override;

    void getInput() override;
    bool supportsSampling() const override;

    void setClipboardText(const std::string &text) override;
    bool getClipboardText(std::string &out) override;

    void startTextInput(const std::string &hintText = "", bool numberKeyboard = false) override;
    bool isTextInputActive() override;
    void endTextInput() override;
};