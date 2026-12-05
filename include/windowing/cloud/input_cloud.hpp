#pragma once
#include <input.hpp>
#include <platforms/cloud/cloud_session.hpp>
#include <se_export.hpp>

/**
 * Input device backed by the gateway's input mailbox. getInput() is called by
 * the runtime once per frame, applies the latest client snapshot to the global
 * Input state, and then runs the same hat/click dispatch the desktop backends
 * do.
 */
class SE_EXPORT InputDevice_Cloud : public InputDevice {
  public:
    InputDevice_Cloud();
    ~InputDevice_Cloud() override;

    std::array<int, 2> getTouchPosition() override;
    bool hasConnectedGamepad() override { return true; }
    void getInput() override;
    std::string openSoftwareKeyboard(const char *hintText) override;
    void setClipboardText(const std::string &text) override;

  private:
    Cloud::InputSnapshot snapshot;
};
