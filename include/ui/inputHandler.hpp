#pragma once
#include "element.hpp"
#include <optional>
#include <timer.hpp>

// fucking xbox bro
#ifdef __XBOX__
#ifdef select
#undef select
#endif
#endif

namespace UI {

class InputHandler {
  public:
    void update(Pool &pool, bool keyboardNav, float uiScale = 1.0f);
    void cancelGestures();
    void restoreFocus(const Pool &pool);
    void resetFocus() {
        deactivateField();
        focusedIndex = NONE;
        focusOrdinal = -1;
    }

    void detachGestures(const Pool &pool);
    void reattachGestures(const Pool &pool);

    bool isEditingText() const { return activeFieldId != 0 && !keyboardOverlayVisible; }
    bool takeRebuildRequest() {
        const bool requested = rebuildRequested;
        rebuildRequested = false;
        return requested;
    }

    // true after a key/button press, false after the pointer moves.
    bool isNavMode() const { return navMode; }

    // TODO: dont hardcode lol
    struct Tooltip {
        static const std::string l();
        static const std::string r();
    };

  private:
    struct Pointer {
        int x = 0, y = 0;
        bool down = false;
        bool pressStart = false;
        bool released = false;
        bool active = false;
    };

    struct Keys {
        static bool up();
        static bool down();
        static bool left();
        static bool right();
        static bool select();
        static bool selectHeld();
        static std::optional<Direction> direction();
    };

    static constexpr int DRAG_ACTIVATION_PX = 8;
    static constexpr float FRICTION = 0.95f;
    static constexpr float MAX_VELOCITY = 4.0f;
    static constexpr float STOP_VELOCITY = 0.01f;
    static constexpr double FLING_WINDOW_MS = 100.0;
    static constexpr float WHEEL_NOTCH_PX = 48.0f;
    static constexpr float KEY_SCROLL_PX = 48.0f;

    Pointer readPointer();

    void beginPress(Pool &pool, const Pointer &pointer);
    void updateDrag(Pool &pool, const Pointer &pointer, double dt);
    bool endPress();
    void updateFling(Pool &pool, const Pointer &pointer, double dt);
    void handleWheel(Pool &pool, const Pointer &pointer, float uiScale);

    uint16_t handleKeys(Pool &pool, bool keyboardNav, uint16_t hovered, float uiScale);
    void updateHighlight(Pool &pool, const Pointer &pointer, uint16_t hovered);

    void setFocus(const Pool &pool, uint16_t index);
    void validateFocus(const Pool &pool);
    bool canFocus(const Pool &pool, uint16_t index, uint16_t modal) const;
    uint16_t firstFocusable(const Pool &pool) const;
    int ordinalOf(const Pool &pool, uint16_t index) const;
    uint16_t findNeighbor(const Pool &pool, uint16_t from, Direction dir) const;

    void refreshFields(Pool &pool);
    void updateFieldPointer(Pool &pool, const Pointer &pointer);
    void processFieldInput(Pool &pool);
    uint16_t findField(const Pool &pool, uint16_t id) const;
    void activateField(Pool &pool, uint16_t index);
    void deactivateField();
    size_t fieldOffsetAt(const Pool &pool, uint16_t index, int px) const;
    void scrollFieldToCaret(Pool &pool, uint16_t index);

    void beginSlide(Pool &pool, const Pointer &pointer);
    void updateSlide(Pool &pool, const Pointer &pointer);

    Timer frameTimer;

    uint16_t focusedIndex = NONE;
    int focusOrdinal = -1;
    bool navMode = false;

    int lastX = -1, lastY = -1;
    size_t lastHeldFrames = 0;

    int pressX = 0, pressY = 0;
    int lastDragY = 0;
    bool dragging = false;
    uint16_t dragTarget = NONE;
    float scrollPos = 0.0f;
    float dragVel = 0.0f;
    double sinceMove = 0.0;

    float wheelRemainder = 0.0f;

    float flingVel = 0.0f;
    uint16_t flingTarget = NONE;

    uint16_t slideId = 0;
    bool sliding = false;

    uint16_t activeFieldId = 0;
    bool activeFieldExternal = false;
    bool fieldSelecting = false;
    bool keyboardOverlayVisible = false;
    bool rebuildRequested = false;
    bool selectBlocked = false;

    uint16_t dragTargetId = 0, flingTargetId = 0;
    bool dragArmed = false, flingArmed = false;
};

} // namespace UI
