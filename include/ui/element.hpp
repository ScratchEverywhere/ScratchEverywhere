#pragma once
#include "textEdit.hpp"
#include "theme.hpp"
#include "types.hpp"
#include <array>
#include <functional>
#include <image.hpp>
#include <memory>
#include <string>
#include <text.hpp>
#include <unordered_map>
#include <unordered_set>

namespace UI {

struct Anim {
    float bobPx = 0.0f, bobHz = 0.0f;      // vertical bobbing
    float pulse = 0.0f, pulseHz = 0.0f;    // scale oscillates by +-pulse (0.05 = +-5%)
    float tiltDeg = 0.0f;                  // fixed rotation, text only
    float swingDeg = 0.0f, swingHz = 0.0f; // rotation oscillates by +-swingDeg around tiltDeg, text only
    Color label = {0, 0, 0, 0};            // text only: if alpha > 0, a tilted label of this color is drawn behind the text
    bool active() const { return bobPx != 0.0f || pulse != 0.0f || tiltDeg != 0.0f || swingDeg != 0.0f; }
};

struct TextProps {
    std::string text;
    std::string translation;
    uint8_t fontId = 0;
    float scale = 1.0f;
    Color color = {0, 0, 0, 255};
    Align hAlign = Align::Start;
    Anim anim = {};
};

struct ImageProps {
    std::string imagePath;
    float scale = 1.0f;
    uint16_t fitSize = 0;
    bool fitBox = false;
    Align hAlign = Align::Start;
    Anim anim = {};
    bool mono = false;
};

struct ScrollState {
    uint16_t id = 0;
    int16_t x = 0, y = 0;
    int16_t extentW = 0, extentH = 0;
};

struct DragPoint {
    int x = 0, y = 0;
    int w = 0, h = 0;

    float tx() const { return w > 0 ? std::clamp(static_cast<float>(x) / static_cast<float>(w), 0.0f, 1.0f) : 0.0f; }
    float ty() const { return h > 0 ? std::clamp(static_cast<float>(y) / static_cast<float>(h), 0.0f, 1.0f) : 0.0f; }
};

struct FieldBinding {
    std::string *value = nullptr;
    TextEdit *edit = nullptr;
    std::shared_ptr<TextObject> valueText, hintText;
    std::function<void()> onChange, onSubmit;
    std::string hint;
    bool external = false;
    Color selectionColor, caretColor;
    bool active = false;

    float widthTo(size_t bytes) const {
        if (!value || !valueText || bytes == 0) return 0.0f;
        return valueText->getStringSize(value->substr(0, std::min(bytes, value->size())))[0];
    }
};

struct Element {
    // children index is higher than parent
    uint16_t parent = NONE, firstChild = NONE, next = NONE;

    ElementKind kind = ElementKind::Box;

    // index into Pool::texts or Pool::images
    uint16_t payloadId = NONE;

    // index into Pool::callbacks
    uint16_t onClickId = NONE;

    // index into Pool::dragCallbacks
    uint16_t onDragId = NONE;

    // index into Pool::fields
    uint16_t fieldId = NONE;

    // use UI::Flag for this
    uint8_t flags = 0;

    Size w = Size::fit();
    Size h = Size::fit();
    uint16_t maxW = 0;
    uint16_t minH = 0;
    ChildDir childDirection = ChildDir::UpDown;
    Align hAlign = Align::Start;
    Align vAlign = Align::Start;
    uint8_t childGap = 0;
    Padding padding;
    Color color;
    uint8_t style = StyleId::None;
    uint8_t state = StateFlag::Normal;
    uint16_t id = 0;

    int16_t ox = 0, oy = 0; // scroll offsets
    int16_t shiftX = 0, shiftY = 0;
    uint16_t clipOwner = NONE;
    Rect rect;

    // for fading
    mutable Color shownColor, shownBorder;
    mutable uint32_t shownAtMs = 0;
    mutable bool hasShown = false;

    // layout - clip
    Rect screenRect() const {
        return {static_cast<int16_t>(rect.x - ox), static_cast<int16_t>(rect.y - oy), rect.w, rect.h};
    }
};

struct ElementProps {
    uint8_t flags = 0;
    Size w = Size::fit();
    Size h = Size::fit();
    // only used if UI::Flag::Floating is set.
    int16_t x = 0, y = 0;
    uint16_t maxW = 0;
    uint16_t minH = 0;
    ChildDir childDirection = ChildDir::UpDown;
    uint8_t childGap = 0;
    Padding padding = {0, 0, 0, 0};
    Align hAlign = Align::Start;
    Align vAlign = Align::Start;
    Color color;
    uint8_t style = StyleId::None;
    uint16_t id = 0;
    int16_t shiftX = 0, shiftY = 0;
    std::function<void()> onClick = nullptr;
    std::function<void(const DragPoint &)> onDrag = nullptr;

    static Element toElement(const ElementProps &p, float k = 1.0f) {
        Element e;
        e.w = p.w.scaled(k);
        e.h = p.h.scaled(k);
        e.maxW = static_cast<uint16_t>(Scaling::i16(p.maxW, k));
        e.minH = static_cast<uint16_t>(Scaling::i16(p.minH, k));
        e.padding = p.padding.scaled(k);
        e.childGap = Scaling::u8(p.childGap, k);
        e.childDirection = p.childDirection;
        e.hAlign = p.hAlign;
        e.vAlign = p.vAlign;
        e.flags = p.flags;
        e.color = p.color;
        e.style = p.style;
        e.id = p.id;
        e.shiftX = Scaling::i16(p.shiftX, k);
        e.shiftY = Scaling::i16(p.shiftY, k);
        e.rect = {Scaling::i16(p.x, k), Scaling::i16(p.y, k), 0, 0};
        return e;
    }
};

struct Pool {
    Rect viewport;
    Rect safeArea;

    std::array<Element, MAX_ELEMENTS> elements;
    uint16_t count = 0;

    std::array<std::shared_ptr<TextObject>, MAX_TEXT_ELEMENTS> texts;
    uint16_t textCount = 0;

    std::array<Anim, MAX_TEXT_ELEMENTS> textAnims;
    std::array<float, MAX_TEXT_ELEMENTS> textBaseScale;
    std::array<uint8_t, MAX_TEXT_ELEMENTS> textFont;

    std::unordered_map<std::string, std::string> wrapCache;

    std::array<ImageProps, MAX_IMAGE_ELEMENTS> images;
    uint16_t imageCount = 0;
    std::unordered_map<std::string, std::shared_ptr<Image>> imageData;
    std::unordered_set<std::string> failedImages;

    std::array<std::function<void()>, MAX_CALLBACKS> callbacks;
    uint16_t callbackCount = 0;

    // Not cleared on rebuild
    std::array<ScrollState, MAX_SCROLL_CONTAINERS> scrollContainers;
    uint16_t scrollContainerCount = 0;

    std::array<std::function<void(const DragPoint &)>, MAX_DRAG_CALLBACKS> dragCallbacks;
    uint16_t dragCallbackCount = 0;

    std::array<FieldBinding, MAX_FIELDS> fields;
    uint16_t fieldCount = 0;

    Rect visibleArea(uint16_t clipOwner) const;

    // basically what element is right on top of x, y
    uint16_t hitTest(int x, int y, bool focusableOnly) const;
    uint16_t modalIndex() const;
    bool isInside(uint16_t index, uint16_t ancestor) const;

    ScrollState *findOrCreateScroll(uint16_t id);
    const ScrollState *findScroll(uint16_t id) const;

    uint16_t firstScrollDescendant(uint16_t host) const;
    uint16_t scrollTarget(uint16_t hit) const;

    uint16_t scrollAncestor(uint16_t index) const;
    static void clampScroll(const Element &container, ScrollState &state);

    void updateScrollBounds();
    void resolveScroll();

    bool scrollTo(uint16_t container, float y, float &appliedY);
    void scrollIntoView(uint16_t index);
};

} // namespace UI
