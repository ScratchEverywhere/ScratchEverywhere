#pragma once
#include <cstdint>
#include <string>

// Save states on the memory card. While Exit is held, or Yellow and Blue together, Green saves
// and Red loads. V.Dream has no Exit button; Yellow and Blue are opposite each other on the controller.
// There is one save per project; the SDK keeps the version before it as a backup.
namespace VFlashSaveStates {

// Watches for the button combinations. Returns the buttons the project should see.
uint32_t filterButtons(uint32_t buttons);

// Carries out a requested save or load. Call between frames, when no script is running.
void update();

// Text to show over the project, or an empty string.
const std::string &message();

// Call once the message is on screen. Saving stops the project for a moment,
// so it waits until the player can see why.
void messageShown();

} // namespace VFlashSaveStates
