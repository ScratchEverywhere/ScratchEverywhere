#include "projectSettings.hpp"
#include "controlsMenu.hpp"
#include "filesystem.hpp"
#include "groupPickerMenu.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "settings.hpp"
#include "unpackMenu.hpp"
#include <unzip.hpp>

ProjectSettingsMenu::ProjectSettingsMenu(const std::string &projectPath) {
    json = SettingsManager::getProjectSettings(projectPath.substr(0, projectPath.size() - 4));
    this->projectPath = projectPath;
    fileSize = FileSystem::formatFilesize(FileSystem::getFileSize(OS::getScratchFolderLocation() + projectPath));

    const std::string unpackedPath = Unzip::unpackedFolderFor(projectPath);
    hasUnpackedCopy = FileSystem::fileExists(unpackedPath) &&
                      !FileSystem::fileExists(unpackedPath + "/.unpacking") &&
                      FileSystem::fileModifiedTime(OS::getScratchFolderLocation() + projectPath) <= FileSystem::fileModifiedTime(unpackedPath);
}

ProjectSettingsMenu::~ProjectSettingsMenu() {
    SettingsManager::saveProjectSettings(json, projectPath.substr(0, projectPath.size() - 4));
}

static std::vector<std::string> getRuntimeBackends() {
    std::vector<std::string> backends;

#ifdef SE_JIT
    backends.push_back("jit");
#endif

    backends.push_back("bytecode");
    backends.push_back("interpreter");

    return backends;
}

void ProjectSettingsMenu::info(UI::Builder &b, const std::string &text) {
    b.text({
        .text = text,
        .fontId = 1,
        .scale = 0.8,
        .color = {255, 255, 255, 255},
    });
}

void ProjectSettingsMenu::callback(UI::Builder &b) {
    if (Input::keyHeldDuration["b"] == 1) {
        MenuManager::changeMenu(MenuManager::lastMenu);
    }
}

void ProjectSettingsMenu::build(UI::Builder &b) {

#if defined(__NDS__) || defined(__3DS__) || defined(__PSP__)
    constexpr bool collisionDefault = false;
#else
    constexpr bool collisionDefault = true;
#endif
#if defined(__PC__) || defined(__SWITCH__) || defined(__WIIU__) || defined(__PS4__) // TODO: maybe add more platforms?
    const bool unpackDefault = projectPath.size() >= 4 && projectPath.compare(projectPath.size() - 4, 4, ".sb3") == 0;
#else
    const bool unpackDefault = false;
#endif
#if defined(__NDS__) || defined(GAMECUBE) || defined(__PSP__) || defined(__XBOX__)
    constexpr bool ramDefault = false;
#else
    constexpr bool ramDefault = true;
#endif
#if defined(__NDS__) || defined(__OGC__) || defined(__3DS__) || defined(__PSP__)
    constexpr bool svgDefault = false;
#else
    constexpr bool svgDefault = true;
#endif

#if defined(__NDS__) || defined(GAMECUBE) || defined(__PSP__)
    const std::string runtimeDefault = "interpreter";
#elif defined(SE_JIT)
    const std::string runtimeDefault = "jit";
#else
    const std::string runtimeDefault = "bytecode";
#endif

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.text = TranslationManager::getTranslation("ui.menu.project"), .scale = 1.15, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});

                  b.element({
                                .flags = UI::Flag::ScrollY,
                                .w = UI::Size::grow(),
                                .h = UI::Size::grow(),
                                .childDirection = UI::ChildDir::UpDown,
                                .childGap = 20,
                                .hAlign = UI::Align::Start,
                            },
                            [&] {
                                b.element({
                                              .flags = UI::Flag::Focusable,
                                              .w = UI::Size::grow(),
                                              .h = UI::Size::fit(),
                                              .childDirection = UI::ChildDir::LeftRight,
                                              .childGap = 5,
                                              .padding = UI::Padding::all(10),
                                              .hAlign = UI::Align::Center,
                                              .vAlign = UI::Align::Center,
                                              .style = UI::StyleId::Button,
                                              .onClick = [&, unpackDefault] {
                                                  SettingsManager::addRecentProject(projectPath);
                                                  if (isToggled("unpack", unpackDefault)) {
                                                      MenuManager::unloadMenu(MenuId::UnpackMenu);
                                                      MenuManager::loadedMenus[MenuId::UnpackMenu] = std::make_unique<UnpackMenu>(projectPath);
                                                      MenuManager::changeMenu(MenuId::UnpackMenu);
                                                      return;
                                                  } else {
                                                      Unzip::filePath = OS::getScratchFolderLocation() + projectPath;
                                                      MenuManager::projectPendingLoad = true;
                                                  }

                                                  return;
                                              },
                                          },
                                          [&] {
                                              b.text({
                                                  .text = TranslationManager::getTranslation("ui.menu.play"),
                                                  .color = {255, 255, 255, 255},
                                                  .hAlign = UI::Align::Center,
                                              });
                                          });

                                section(b, "ui.menu.info");

                                info(b, projectPath);
                                info(b, fileSize);

                                section(b, "ui.groups.group");

                                {
                                    const size_t slash = projectPath.find_last_of('/');
                                    info(b, slash == std::string::npos ? TranslationManager::getTranslation("ui.groups.none") : projectPath.substr(0, slash));
                                }
                                button(b, "ui.groups.move", [this] {
                                    MenuManager::unloadMenu(MenuId::GroupPickerMenu);
                                    MenuManager::loadedMenus[MenuId::GroupPickerMenu] = std::make_unique<GroupPickerMenu>(projectPath);
                                    MenuManager::changeMenu(MenuId::GroupPickerMenu);
                                });

                                section(b, "ui.menu.projectSettings");

                                if (Input::hasConnectedGamepad()) {
                                    button(b, "ui.settings.controls", [&] {
                                        MenuManager::unloadMenu(MenuId::ControlsMenu);
                                        MenuManager::loadedMenus[MenuId::ControlsMenu] = std::make_unique<ControlsMenu>(projectPath, json);
                                        MenuManager::changeMenu(MenuId::ControlsMenu);
                                        return;
                                    });
                                }

#if defined(PLATFORM_HAS_TOUCH) && !defined(PLATFORM_HAS_MOUSE) && !defined(__3DS__) && !defined(__NDS__)
                                dropdown(b, "onScreenControls", "ui.settings.onScreenControls", {"auto", "on", "off"}, "auto");
#endif

                                toggle(b, "debugVars", "ui.settings.fps", false);
#if defined(__3DS__) || defined(__NDS__)
                                toggle(b, "bottomScreen", "ui.settings.bottom", false);
#endif

                                toggle(b, "unpack", hasUnpackedCopy ? "ui.settings.useUnpacked" : "ui.settings.unpack", unpackDefault);

                                dropdown(b, "runtime", "ui.settings.runtime", getRuntimeBackends(), runtimeDefault);

                                toggle(b, "highQualitySvgs", "ui.settings.svg", unpackDefault);

                                toggle(b, "accuratePen", "ui.settings.penMode", true);

                                toggle(b, "accurateCollision", "ui.settings.collisionMode", collisionDefault);

                                toggle(b, "warpTimer", "ui.settings.warp", true);

                                if (!isToggled("unpack", unpackDefault))
                                    toggle(b, "sb3InRam", "ui.settings.keepProjectInRam", ramDefault);
                            });
              });
}
