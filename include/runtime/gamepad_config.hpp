#pragma once
#include <se_export.hpp>
#include <string>

// for the ScratchAddons Gamepad addon
namespace GamepadConfig {

constexpr int ButtonCount = 16;
constexpr int AxisCount = 4;

struct State {
    float buttons[ButtonCount] = {};
    float axes[AxisCount] = {};
};

SE_EXPORT void clear();

SE_EXPORT bool parseComment(const std::string &commentText);

SE_EXPORT bool isGamepadComment(const std::string &commentText);

SE_EXPORT void setBackendSupported(bool supported);

SE_EXPORT void setCustomControls(bool hasCustomControls);

SE_EXPORT bool isActive();

SE_EXPORT bool overridesKeys();

SE_EXPORT void updateFromButtons(bool allowMouseMode = false, bool useAnalogSticks = true);

SE_EXPORT void update(const State &state);

SE_EXPORT void sample(const State &state);

SE_EXPORT void sampleFromButtons(bool useAnalogSticks = true);

SE_EXPORT void setMouseModeEnabled(bool enabled);

SE_EXPORT void updateDefaultCursor(const State &state);

SE_EXPORT void applyCursor();

SE_EXPORT std::string scratchKeyFromDomKey(const std::string &domKey);

} // namespace GamepadConfig
