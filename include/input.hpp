#pragma once
#include <algorithm>
#include <array>
#include <fstream>
#include <functional>
#include <map>
#include <os.hpp>
#include <runtime.hpp>
#include <se_export.hpp>
#include <se_json.hpp>
#include <string>
#include <unordered_set>
#include <vector>

#include <input_strings.hpp>
#include <text_events.hpp>

struct SE_EXPORT InputTouch {
    int x = 0;
    int y = 0;
};

enum class SE_EXPORT ControllerType : uint8_t {
    Xbox,
    Playstation,
    Nintendo, // normal controller layout, ex: pro controllers, gamecube, the like
    Wiimote,
    WiimoteNunchuk,
    Unknown,
};

class SE_EXPORT InputDevice {
  private:
    ControllerType controllerType = ControllerType::Unknown;

  public:
    InputDevice() = default;
    virtual ~InputDevice() = default;

    void setControllerType(ControllerType type) { this->controllerType = type; };
    ControllerType getControllerType() const { return controllerType; };

    virtual std::array<int, 2> getTouchPosition() = 0;

    // all currently-held touch points in render/window pixel space
    virtual std::vector<InputTouch> getTouches() { return {}; }

    virtual bool hasConnectedGamepad() { return false; }

    virtual void getInput() = 0;

    /**
     * Whether getInput() can be called any number of times between logic steps (see Input::sample()).
     * Backends whose getInput() consumes edge-triggered state must leave this off.
     */
    virtual bool supportsSampling() const { return false; }

    virtual std::string openSoftwareKeyboard(const char *hintText);

    virtual void setClipboardText(const std::string &text) {};
    virtual bool getClipboardText(std::string &out) { return false; }

    virtual void startTextInput(const std::string &hintText = "", bool numberKeyboard = false);
    virtual bool isTextInputActive();
    virtual void endTextInput();
};

extern InputDevice *globalInputDevice;

class SE_EXPORT Input {
  public:
    struct Mouse {
        double x;
        double y;
        int rawX;
        int rawY;
        size_t heldFrames;
        bool isPressed;
        bool isMoving;
        bool isUnplaced;

        enum {
            LEFT,
            MIDDLE,
            RIGHT
        } mouseButton;
    };
    static Mouse mousePointer;

    static double mouseX();
    static double mouseY();
    static float mouseTouchX();
    static float mouseTouchY();
    static Sprite *draggingSprite;

    static int controllerDeadzonePercent();
    static void reloadControllerDeadzone();
    static int deadzoneX();
    static int deadzoneY();

    static int mouseScrollDelta;
    static float mouseScrollPrecise;

    static std::pair<float, float> leftJoystick;
    static std::pair<float, float> rightJoystick;

    static std::vector<std::string> inputButtons;
    static std::vector<std::string> inputKeys;
    static void applyShiftedKeys();
    static std::map<std::string, std::string> inputControls;
    static std::vector<std::string> inputBuffer;
    static std::unordered_map<std::string, int> keyHeldDuration;
    static bool keyPressedOrRepeated(const std::string &key);
    static const std::vector<std::string> *keyEvents;
    static std::unordered_set<Block *> codePressedBlockOpcodes;

    static std::string inputText;
    static bool textAccepted;

    static void requestText(const std::string &hintText, std::function<void(const std::string &)> done, const std::string &initialText = "");
    static void pollText();

    static InputDevice *getGlobalInputDevice();
    static void setGlobalInputDevice(InputDevice *device);
    static void destroyGlobalInputDevice();

    static void applyControls(std::string controlsFilePath = "");

    static int inputViewportX, inputViewportY, inputViewportW, inputViewportH;
    static void setInputViewport(int x, int y, int w, int h);
    static void clearInputViewport();
    static bool hasInputViewport();
    static void applyInputViewportOffset(int &x, int &y);
    static void scaleViewportToRenderSpace(int &x, int &y, int renderWidth, int renderHeight);

    static void *inputWindowHandleOverride;
    static void setInputWindowHandle(void *handle);
    static void clearInputWindowHandle();

    static void clampMouseToStage();

    static void buttonPress(std::string button);
    static std::string convertToKey(const Value keyName, const bool uppercaseKeys = false);
    static bool checkSequenceMatch(const std::vector<std::string> sequence);

    // input device specific functions
    // TODO: remove these and rely on getInputDevice to access functions

    static void setControllerType(ControllerType type);
    static ControllerType getControllerType();

    static std::array<int, 2> getTouchPosition();

    // all currently-held touch points
    // (falls back to the primary touch point)
    static std::vector<InputTouch> getTouches();

    static bool hasConnectedGamepad();

    static void getInput();

    static bool sampling;

    /**
     * Polls the device between two logic steps so that a press shorter than the step interval is not missed.
     */
    static void sample();

    /** Remembers the keys currently down, while sampling. */
    static void latchKeys();
    /** Adds the remembered keys to the polled ones, then forgets them. */
    static void applyLatchedKeys();
    /** Remembers the mouse button currently down, while sampling. */
    static void latchMouse();
    /** Presses the mouse where a remembered tap happened if it is not down now, then forgets it. */
    static void applyLatchedMouse();
    /** Forgets everything remembered. */
    static void clearLatched();

    static std::string openSoftwareKeyboard(const char *hintText);

    static void setClipboardText(const std::string &text);
    static std::string getClipboardText();

    static std::vector<TextEvent> textEvents;
    static bool textEventsNative;
    static bool textEditorActive;
    static bool sendTypedText(const std::string &text);
    static bool sendTextKey(TextKey key, uint8_t mods);

    static void startTextInput(const std::string &hintText = "", bool numberKeyboard = false);
    static bool isTextInputActive();
    static void endTextInput();
};
