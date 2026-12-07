#import <Cocoa/Cocoa.h>

#include "input_cocoa.hpp"
#include "window_cocoa.hpp"
#include <blockExecutor.hpp>
#include <renderer.hpp>

CocoaInputState &cocoaInputState() {
    static CocoaInputState state;
    return state;
}

InputDevice_Cocoa::InputDevice_Cocoa() {}
InputDevice_Cocoa::~InputDevice_Cocoa() {}

std::array<int, 2> InputDevice_Cocoa::getTouchPosition() {
    std::array<int, 2> pos = {0, 0};

    Renderer *renderer = Render::getGlobalRenderer();
    if (renderer && renderer->window) {
        static_cast<WindowCocoa *>(renderer->window)->getMousePosition(pos[0], pos[1]);
    }

    Input::mousePointer.rawX = pos[0];
    Input::mousePointer.rawY = pos[1];

    Input::applyInputViewportOffset(pos[0], pos[1]);
    Input::scaleViewportToRenderSpace(pos[0], pos[1], Render::getWidth(), Render::getHeight());
    return pos;
}

void InputDevice_Cocoa::getInput() {
    Input::inputButtons.clear();
    Input::inputKeys.clear();
    Input::mousePointer.isPressed = false;

    CocoaInputState &state = cocoaInputState();

    for (const std::string &key : state.heldKeys) {
        Input::inputKeys.push_back(key);
    }
    if (!Input::inputKeys.empty()) Input::inputKeys.push_back("any");
    BlockExecutor::executeKeyHats();

    const std::array<int, 2> rawMouse = getTouchPosition();
    const auto coords = Scratch::screenToScratchCoords(rawMouse[0], rawMouse[1], Render::getWidth(), Render::getHeight());
    Input::mousePointer.x = coords.first;
    Input::mousePointer.y = coords.second;
    Input::clampMouseToStage();

    if (state.leftDown || state.rightDown || state.middleDown) Input::mousePointer.isPressed = true;

    if (state.rightDown) {
        Input::mousePointer.mouseButton = Input::Mouse::RIGHT;
    } else if (state.middleDown) {
        Input::mousePointer.mouseButton = Input::Mouse::MIDDLE;
    } else {
        Input::mousePointer.mouseButton = Input::Mouse::LEFT;
    }

    BlockExecutor::doSpriteClicking();
}

void InputDevice_Cocoa::setClipboardText(const std::string &text) {
    @autoreleasepool {
        NSString *string = [NSString stringWithUTF8String:text.c_str()];
        if (!string) return;
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        [pasteboard clearContents];
        [pasteboard setString:string forType:NSPasteboardTypeString];
    }
}

void InputDevice_Cocoa::startTextInput(const std::string &, bool) {
    cocoaInputState().textInputActive = true;
}

bool InputDevice_Cocoa::isTextInputActive() {
    return cocoaInputState().textInputActive;
}

void InputDevice_Cocoa::endTextInput() {
    cocoaInputState().textInputActive = false;
}
