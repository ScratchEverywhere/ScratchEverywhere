#include "popupMenu.hpp"
#include "menuManager.hpp"
#include "types.hpp"

PopupMenu::PopupMenu(PopupType type, const std::string &text) : text(text), type(type) {
    MenuManager::canChangeTabs = false;
}

PopupMenu::~PopupMenu() {
}

void PopupMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childDirection = UI::ChildDir::UpDown,
              },
              [&] {
                  b.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::grow(),
                                .padding = UI::Padding::all(20),
                                .hAlign = UI::Align::Center,
                                .vAlign = UI::Align::Center,
                            },
                            [&] {
                                b.text({
                                    .text = text,
                                    .fontId = 1,
                                    .color = UI::Theme::palette.text,
                                    .hAlign = UI::Align::Center,
                                });
                            });

                  b.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::fit(),
                                .childDirection = UI::ChildDir::UpDown,
                                .childGap = 8,
                                .padding = UI::Padding::axis(10, 10),
                                .hAlign = UI::Align::Center,
                                .vAlign = UI::Align::Center,
                            },
                            [&] {
                                auto choice = [&](const std::string &label, int value) {
                                    button(b, label, [this, value] { accepted = value; });
                                };

                                switch (type) {
                                case PopupType::AcceptOrCancel:
                                    choice("ui.popup.accept", 1);
                                    choice("ui.popup.cancel", 0);
                                    break;
                                case PopupType::Acknowledgement:
                                    choice("ui.popup.ok", 1);
                                    break;
                                case PopupType::AllowDenyRemember:
                                    choice("ui.popup.allowAll", 1);
                                    choice("ui.popup.deny", 0);
                                    choice("ui.popup.alwaysAllowAll", 2);
                                    break;
                                }
                            });
              });
}