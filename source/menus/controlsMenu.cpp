#include "controlsMenu.hpp"
#include "input.hpp"
#include "menuManager.hpp"
#include "translation.hpp"
#include <log.hpp>
#include <unzip.hpp>

ControlsMenu::ControlsMenu(const std::string &projectPath, sejson::Mut &json) : json(json), projectPath(projectPath) {
    MenuManager::canChangeTabs = false;
    hadOriginalControls = json.contains("controls");
    if (hadOriginalControls) originalControls = json["controls"];
    loadControls();
}

ControlsMenu::~ControlsMenu() {
}

void ControlsMenu::loadControls() {
    Unzip::filePath = OS::getScratchFolderLocation() + projectPath;
    Unzip::projectOpened = 0;
    Unzip::threadFinished = false;
    Unzip::openScratchProject(nullptr);

    if (Unzip::projectOpened == 1) {
        controls = Scratch::getUsedControls();
        Scratch::cleanupScratchProject();
    } else {
        Log::logCritical("Failed to load project for ControlsMenu.", false);
    }
    Unzip::filePath = "";
    Input::applyControls();
}

void ControlsMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.translation = "ui.menu.controls", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});

                  if (controls.empty()) buildNoControls(b);
                  else buildControls(b);
              });
}

void ControlsMenu::buildNoControls(UI::Builder &b) {
    b.text({.translation = "ui.controls.none", .color = UI::Theme::palette.text});
    button(b, "ui.action.back", [&] {
        MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
        MenuManager::canChangeTabs = true;
        MenuManager::toUnload = MenuId::ControlsMenu;
        return;
    });
}

void ControlsMenu::callback(UI::Builder &b) {
    if (!listeningControl.empty()) {
        auto it = std::find(Input::inputKeys.begin(), Input::inputKeys.end(), "any");
        if (it != Input::inputKeys.end()) {
            Input::inputKeys.erase(it);
        }

        if (!Input::inputKeys.empty()) {
            std::string pressedKey = Input::inputKeys.back();
            for (const auto &pair : Input::inputControls) {
                if (pair.second == pressedKey) {
                    json["controls"][listeningControl] = pair.first;
                    break;
                }
            }
            listeningControl.clear();
            b.dirty = true;
            // wait till nothing is pressed;
            while (!Input::inputKeys.empty() && Render::appShouldRun()) {
                Input::getInput();
            }
        }
    }
}

void ControlsMenu::buildControls(UI::Builder &b) {
    b.element({.flags = UI::Flag::ScrollY,
               .w = UI::Size::grow(),
               .h = UI::Size::grow(),
               .childDirection = UI::ChildDir::UpDown,
               .childGap = 20,
               .hAlign = UI::Align::Start,
               .id = 0xF024},
              [&] {
                  for (const std::string &control : controls) {
                      std::string controllerControl;

                      if (json.contains("controls") && json["controls"].contains(control)) {
                          controllerControl = json["controls"][control].get<std::string>();
                      } else {
                          for (const auto &pair : Input::inputControls) {
                              if (pair.second == control) {
                                  controllerControl = pair.first;
                                  break;
                              }
                          }
                      }

                      std::string label = (listeningControl == control)
                                              ? (control + " -> ...")
                                              : (control + " -> " + controllerControl);

                      button(b, label, [this, control] {
                          // wait till A isnt pressed
                          while (!Input::inputKeys.empty() && Render::appShouldRun()) {
                              Input::getInput();
                          }
                          listeningControl = control;
                      });
                  }

                  button(b, "ui.action.apply", [&] {
                      listeningControl.clear();
                      MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
                      MenuManager::canChangeTabs = true;
                      MenuManager::toUnload = MenuId::ControlsMenu;
                  });
                  button(b, "ui.action.cancel", [this] {
                      listeningControl.clear();
                      if (hadOriginalControls) json["controls"] = originalControls;
                      else json.erase("controls");
                      MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
                      MenuManager::canChangeTabs = true;
                      MenuManager::toUnload = MenuId::ControlsMenu;
                  });
              });
}