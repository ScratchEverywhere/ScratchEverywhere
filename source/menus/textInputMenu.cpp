#include "textInputMenu.hpp"
#include "menuManager.hpp"
#include "types.hpp"
#include "ui.hpp"

TextInputMenu::TextInputMenu(const std::string &hintText) {
    Input::startTextInput(hintText);
    this->hintText = hintText;
    oldCanChangeTabs = MenuManager::canChangeTabs;
    MenuManager::canChangeTabs = false;
}

TextInputMenu::~TextInputMenu() {
    MenuManager::canChangeTabs = oldCanChangeTabs;
}

void TextInputMenu::callback(UI::Builder &b) {
    if (oldInputText != Input::inputText) {
        oldInputText = Input::inputText;
        b.dirty = true;
    }
    if (!Input::isTextInputActive()) {
        shouldEnd = true;
    }
}

void TextInputMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .padding = UI::Padding::all(10),
              },
              [&] {
                  b.text({.text = "Enter Text", .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
              });
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 20,
                  .padding = UI::Padding::axis(5, 0),
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.text = hintText, .scale = 0.75, .color = UI::Theme::palette.textHint});
                  b.text({.text = Input::inputText + "|", .fontId = 1, .color = UI::Theme::palette.text});
              });
}
