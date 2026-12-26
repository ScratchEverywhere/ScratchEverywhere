#include "groupPickerMenu.hpp"
#include "input.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "projectMenu.hpp"
#include "projectSettings.hpp"
#include <log.hpp>
#include <memory>
#include <translation.hpp>
#include <unzip.hpp>

GroupPickerMenu::GroupPickerMenu(const std::string &projectPath) : projectPath(projectPath) {
    const size_t slash = projectPath.find_last_of('/');
    currentGroup = slash == std::string::npos ? "" : projectPath.substr(0, slash);
    groups = Unzip::getProjectFolders(OS::getScratchFolderLocation());
}

GroupPickerMenu::~GroupPickerMenu() {
}

void GroupPickerMenu::callback(UI::Builder &b) {
    if (MenuManager::backPressed()) MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
}

void GroupPickerMenu::moveTo(const std::string &group) {
    const size_t slash = projectPath.find_last_of('/');
    const std::string file = slash == std::string::npos ? projectPath : projectPath.substr(slash + 1);
    const std::string newPath = group.empty() ? file : group + "/" + file;

    MenuManager::unloadMenu(MenuId::ProjectSettingsMenu);

    std::string err;
    if (!Unzip::moveProject(projectPath, newPath, err)) {
        Log::logError("Failed to move project '" + projectPath + "' to '" + newPath + "': " + err);
        error = TranslationManager::getTranslation(err == "exists" ? "ui.groups.exists" : "ui.groups.failed");
        MenuManager::loadedMenus[MenuId::ProjectSettingsMenu] = std::make_unique<ProjectSettingsMenu>(projectPath);
        return;
    }

    auto projectMenu = MenuManager::loadedMenus.find(MenuId::ProjectMenu);
    if (projectMenu != MenuManager::loadedMenus.end()) static_cast<ProjectMenu *>(projectMenu->second.get())->refresh();

    MenuManager::toUnload = MenuId::GroupPickerMenu;
    MenuManager::changeMenu(MenuId::ProjectMenu);
}

void GroupPickerMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.text = TranslationManager::getTranslation("ui.groups.choose"), .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  if (!error.empty())
                      b.text({.text = error, .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textError, .hAlign = UI::Align::Center});

                  b.element({.flags = UI::Flag::ScrollY,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::UpDown,
                             .childGap = 10,
                             .hAlign = UI::Align::Start,
                             .id = 0xF023},
                            [&] {
                                button(b, "ui.groups.new", [this] { Input::requestText(TranslationManager::getTranslation("ui.groups.enterName"), [this](const std::string &answer) {
                                                                        const std::string name = Unzip::sanitizeGroupName(answer);
                                                                        if (name.empty()) return;
                                                                        if (name == currentGroup) return;
                                                                        moveTo(name);
                                                                    }); }, true);

                                if (!currentGroup.empty()) button(b, "ui.groups.none", [this] { moveTo(""); }, true);

                                for (const auto &group : groups) {
                                    if (group == currentGroup) continue;
                                    button(b, group, [this, group] { moveTo(group); }, true);
                                }
                            });
              });
}
