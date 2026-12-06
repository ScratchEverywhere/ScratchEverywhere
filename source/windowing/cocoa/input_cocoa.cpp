#include "input_cocoa.hpp"

InputDevice_Cocoa::InputDevice_Cocoa() {}
InputDevice_Cocoa::~InputDevice_Cocoa() {}

std::array<int, 2> InputDevice_Cocoa::getTouchPosition() {
    return {0, 0};
}

void InputDevice_Cocoa::getInput() {}
