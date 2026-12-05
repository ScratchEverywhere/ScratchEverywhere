#!/usr/bin/env python3
"""Exercise the production Xbox 360 pointer routing and native text-input lifecycle."""
import pathlib
import re
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
source = (ROOT / 'source/windowing/xbox360/input_xbox360.cpp').read_text()
header = (ROOT / 'include/windowing/xbox360/input_xbox360.hpp').read_text()
strip_includes = lambda s: '\n'.join(line for line in s.splitlines() if not line.startswith(('#include', '#pragma once')))
buttons = sorted(set(re.findall(r'INPUT_GAMEPAD_[A-Z_]+', source)))
constants = '\n'.join(f'constexpr uint16_t {name} = 1u << {i};' for i, name in enumerate(buttons))
driver = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
#include <platforms/xbox360/utf16.hpp>
struct Timer { double getTimeMsDouble() { return 16; } void start() {} };
enum class ControllerType { Xbox };
struct InputDevice {
 virtual ~InputDevice() = default;
 void setControllerType(ControllerType) {}
 virtual std::array<int,2> getTouchPosition() = 0;
 virtual bool hasConnectedGamepad() = 0;
 virtual void getInput() = 0;
 virtual std::string openSoftwareKeyboard(const char *) = 0;
 virtual void startTextInput(const std::string &, bool) = 0;
 virtual bool isTextInputActive() = 0;
 virtual void endTextInput() = 0;
};
namespace Input {
 struct Mouse { int x=0,y=0,rawX=0,rawY=0; bool isPressed=false,isMoving=false; } mousePointer;
 std::vector<std::string> inputButtons,inputKeys;
 std::pair<float,float> leftJoystick,rightJoystick;
 std::string inputText;
 void buttonPress(const std::string &s) { inputButtons.push_back(s); }
}
namespace BlockExecutor { void executeKeyHats() {} void doSpriteClicking() {} }
enum class MenuId { Ingame, MainMenu, ProjectMenu, PauseMenu, TextInputMenu };
namespace MenuManager { MenuId currentMenu = MenuId::Ingame; }
namespace Render {
 float renderScale=1;
 struct Renderer { bool hasFrameBegan = true; } renderer;
 Renderer *getGlobalRenderer() { return &renderer; }
 int getWidth() { return 1280; } int getHeight() { return 720; }
 bool appShouldRun() { return true; }
 void beginFrame(int,int,int,int) { renderer.hasFrameBegan=true; }
 void endFrame() { renderer.hasFrameBegan=false; }
}
struct Pad { uint16_t buttons=0; int16_t thumb_lx=0,thumb_ly=0,thumb_rx=0,thumb_ry=0; uint8_t left_trigger=0,right_trigger=0; };
struct State { Pad gamepad; };
struct WindowXbox360 {
 State state;
 bool connected=true;
 static WindowXbox360 *active();
 bool hasConnectedGamepad() const { return connected; }
 const State &controllerState() const { return state; }
} window;
WindowXbox360 *WindowXbox360::active() { return &window; }
namespace Log { void log(const std::string &) {} }
constexpr uint32_t ERROR_SUCCESS=0,ERROR_IO_PENDING=997,ERROR_IO_INCOMPLETE=996;
constexpr uint32_t XSDK_XAM_GAMERTAG_BYTES=16,XSDK_XAM_USERS=4;
struct XAM_OVERLAPPED { uint32_t extended_error=0; };
bool cancelled=false; int calls=0,waits=0;
uint32_t xsdk_xam_signed_in_user(uint32_t *u,char *) { *u=0; return ERROR_SUCCESS; }
uint32_t xsdk_xam_keyboard(uint32_t,const uint16_t *,const uint16_t *prompt,const uint16_t *,uint16_t *out,uint32_t,XAM_OVERLAPPED *overlapped) {
 ++calls; waits=0;
 assert(Xbox360::utf16ToUtf8(prompt)=="Question");
 out[0]='O'; out[1]='K'; out[2]=0;
 overlapped->extended_error=cancelled ? 1 : 0;
 return ERROR_IO_PENDING;
}
uint32_t xsdk_xam_wait(XAM_OVERLAPPED *,uint32_t,void *) { return waits++ == 0 ? ERROR_IO_INCOMPLETE : ERROR_SUCCESS; }
void xsdk_thread_sleep(int) {}
'''
checks = r'''
int main() {
 InputDeviceXbox360 input;
 window.state.gamepad.buttons=INPUT_GAMEPAD_LEFT_SHOULDER|INPUT_GAMEPAD_RIGHT_SHOULDER;
 window.state.gamepad.thumb_lx=32767;
 input.getInput();
 assert(Input::mousePointer.isMoving && Input::mousePointer.isPressed);
 assert(Input::mousePointer.x>0);
#ifdef ENABLE_MENU
 const int x=Input::mousePointer.x;
 for (auto menu : {MenuId::MainMenu, MenuId::ProjectMenu, MenuId::PauseMenu, MenuId::TextInputMenu}) {
  MenuManager::currentMenu=menu;
  input.getInput();
  assert(!Input::mousePointer.isMoving && !Input::mousePointer.isPressed);
  assert(Input::mousePointer.x==x);
  assert(!Input::inputButtons.empty()); // Controller navigation still works.
 }
 MenuManager::currentMenu=MenuId::Ingame;
#endif
 input.startTextInput("Question");
 assert(input.isTextInputActive() && calls==0); // Deferred until outside UI callbacks.
 input.getInput();
 assert(calls==1 && !input.isTextInputActive() && Input::inputText=="OK");
 assert(!Input::mousePointer.isMoving && !Input::mousePointer.isPressed);
 assert(Input::inputButtons.empty()); // Dismissal must not activate a menu item this frame.
 assert(Render::renderer.hasFrameBegan); // Restore interrupted presentation.
 input.startTextInput("Question");
 input.endTextInput();
 input.getInput();
 assert(calls==1 && !input.isTextInputActive()); // Pending request cancelled.
 cancelled=true;
 input.startTextInput("Question");
 input.getInput();
 assert(calls==2 && !input.isTextInputActive() && Input::inputText.empty());
 window.connected=false;
 input.getInput();
 assert(!Input::mousePointer.isMoving && !Input::mousePointer.isPressed);
 std::cout << "PASS: Xbox 360 pointer routing and native keyboard lifecycle\n";
}
'''
with tempfile.TemporaryDirectory(prefix='se-xbox360-input-') as tmp:
    path = pathlib.Path(tmp)
    cpp = path / 'input.cpp'
    cpp.write_text(driver + constants + '\n' + strip_includes(header) + '\n' + strip_includes(source) + checks)
    for menu in [False, True]:
        exe = path / ('menu' if menu else 'standalone')
        subprocess.run(['c++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-I'+str(ROOT/'include'), *(['-DENABLE_MENU'] if menu else []), str(cpp), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
