#pragma once
#include "element.hpp"
#include "inputHandler.hpp"
#include "painter.hpp"
#include "theme.hpp"
#include "types.hpp"

namespace UI {

struct TextFieldProps {
    std::string *value = nullptr;
    TextEdit *edit = nullptr;
    uint16_t id = 0;

    std::string placeholder;
    Size w = Size::grow();
    Size h = Size::fit();
    uint16_t maxW = 0;
    Padding padding = Padding::axis(14, 14);
    uint8_t style = StyleId::TextField;
    uint8_t fontId = 0;
    float scale = 1.0f;
    Color textColor = Theme::palette.text;
    Color placeholderColor = Theme::palette.textFieldHint;
    Color selectionColor = Theme::palette.selection;
    Color caretColor = Theme::palette.text;

    std::function<void()> onChange = nullptr;
    std::function<void()> onSubmit = nullptr;
    bool external = false;
    std::string hint;
};

class Builder {
  public:
    const float ingameScale = 1.0f; // TODO: customizable?
    float scale = 0.5f;
    bool dirty = true;
    bool keyboardNav = true;

    bool shouldRebuild();
    void begin(Pool *pool);
    void end();
    void layout();
    void input();
    void cleanup();

    void resetFocus() { inputHandler.resetFocus(); }
    bool isNavMode() const { return inputHandler.isNavMode(); }

    template <class F>
    uint16_t element(const ElementProps &p, F &&body) {
        const uint16_t id = push(makeElement(p));
        body();
        pop();
        return id;
    }

    uint16_t element(const ElementProps &p) { return leaf(makeElement(p)); }

    uint16_t text(const TextProps &props);
    uint16_t textField(const TextFieldProps &props);

    bool isEditingText() const { return inputHandler.isEditingText(); }
    float safeWidth() const { return pool ? static_cast<float>(pool->safeArea.w) / scale : 0.0f; }
    float safeHeight() const { return pool ? static_cast<float>(pool->safeArea.h) / scale : 0.0f; }
    uint16_t image(const ImageProps &props);

    struct Insets {
        int16_t left = 0, top = 0, right = 0, bottom = 0;
    };

    void setSafeArea(float percentage, int screenW, int screenH) {
        const int x = static_cast<int>(std::lround(screenW * (1.0f - percentage) * 0.5f));
        const int y = static_cast<int>(std::lround(screenH * (1.0f - percentage) * 0.5f));
        setSafeInsets({static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(x), static_cast<int16_t>(y)});
    }

  private:
    static constexpr uint8_t MAX_DEPTH = 16;
    Insets safeInsets;

    Element makeElement(const ElementProps &p);
    uint16_t append(const Element &e);
    uint16_t push(const Element &e);
    uint16_t leaf(const Element &e);
    void pop();
    Image *loadImage(const std::string &path);
    Rect windowRect() const;

    void setSafeInsets(const Insets &i) {
        safeInsets = i;
        dirty = true;
    }

    struct Axis {
        bool horizontal;

        int16_t &mainSize(Element &e) const { return horizontal ? e.rect.w : e.rect.h; }
        int16_t &crossSize(Element &e) const { return horizontal ? e.rect.h : e.rect.w; }
        Size mainStyle(const Element &e) const { return horizontal ? e.w : e.h; }
        Size crossStyle(const Element &e) const { return horizontal ? e.h : e.w; }
        int mainPaddingStart(const Padding &p) const { return horizontal ? p.left : p.up; }
        int mainPaddingEnd(const Padding &p) const { return horizontal ? p.right : p.down; }
        int crossPaddingStart(const Padding &p) const { return horizontal ? p.up : p.left; }
        int crossPaddingEnd(const Padding &p) const { return horizontal ? p.down : p.right; }
    };

    void measure();
    void measureText(Element &e);
    void measureBox(Element &e);
    void accumulateFit();
    int parentContentWidth(const Element &e) const;
    int parentContentHeight(const Element &e) const;
    void arrangeLinear(Element &parent);
    int flowChildren(Element &parent, bool place);

    Pool *pool = nullptr;
    uint16_t stack[MAX_DEPTH];
    uint16_t lastChild[MAX_DEPTH];
    uint8_t depth = 0;
    uint8_t skipped = 0;

    Rect lastWindow;
    InputHandler inputHandler;
};

} // namespace UI
