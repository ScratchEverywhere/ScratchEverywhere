#include "mainMenu.hpp"
#include "filesystem.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "settings.hpp"
#include "types.hpp"
#include <translation.hpp>
#include <unzip.hpp>
#include <version_config.h>

static std::string getVersion() {
    std::string versionStr;
    switch (SE_VERSION_TYPE) {
    case SE_VERSION_TYPE_RELEASE:
        versionStr = TranslationManager::getTranslation("version.prefix.release") + " " + SE_VERSION_DISPLAY;
        break;
    case SE_VERSION_TYPE_BETA:
        versionStr = TranslationManager::getTranslation("version.prefix.beta") + " " + SE_VERSION_DISPLAY;
        break;
    case SE_VERSION_TYPE_ALPHA:
        versionStr = TranslationManager::getTranslation("version.prefix.alpha") + " " + SE_VERSION_DISPLAY;
        break;
    case SE_VERSION_TYPE_RELEASE_CANDIDATE:
        versionStr = TranslationManager::getTranslation("version.prefix.releaseCanidate") + " " + SE_VERSION_DISPLAY;
        break;
    case SE_VERSION_TYPE_NIGHTLY:
        versionStr = TranslationManager::getTranslation("version.prefix.nightly") + " " + SE_VERSION_DISPLAY;
        break;
    default:
        versionStr = TranslationManager::getTranslation("version.prefix.dev");
        break;
    }
    return versionStr;
}

MainMenu::MainMenu() : splash(TranslationManager::getSplashText()), version(getVersion()) {
    MenuManager::canChangeTabs = true;
}

MainMenu::~MainMenu() {
}

void MainMenu::build(UI::Builder &b) {

    // the svg logo takes really long to decode, so lower end devices get png version
#if defined(__NDS__) || defined(__PSP__) || defined(GAMECUBE) || defined(__3DS__)
    const std::string logoPath = "gfx/menu/logo.png";
#else
    const std::string logoPath = "gfx/menu/logo.svg";
#endif

    b.element({
                  .flags = UI::Flag::ScrollY,
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childDirection = UI::ChildDir::UpDown,
                  .childGap = 10,
                  .padding = UI::Padding::all(20),
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.element({.padding = {24, 24, 0, 10}, .hAlign = UI::Align::Center}, [&] {
                      b.image({
                          .imagePath = logoPath,
                          .scale = 1.25,
                          .anim = {.pulse = 0.03f, .pulseHz = 0.5f},
                      });
                  });
                  b.element({.padding = {48, 48, 0, 44}, .hAlign = UI::Align::Center}, [&] {
                      b.text({
                          .text = splash,
                          .fontId = 0,
                          .scale = 1.0f,
                          .color = {0, 0, 0, 255},
                          .hAlign = UI::Align::Center,
                          .anim = {.pulse = 0.03f, .pulseHz = 1.0f, .swingDeg = 6.0f, .swingHz = 0.2f, .label = {219, 144, 226, 255}},
                      });
                  });

                  std::vector<std::string> recent;
                  for (const auto &name : SettingsManager::getRecentProjects()) {
                      if (name.size() > 4 && FileSystem::fileExists(OS::getScratchFolderLocation() + name)) recent.push_back(name);
                      if (recent.size() >= 3) break;
                  }
                  if (!recent.empty()) {
                      b.text({.text = TranslationManager::getTranslation("ui.menu.recentlyPlayed"), .fontId = 0, .scale = 0.9f, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                      b.element({.flags = UI::Flag::EqualRowHeight,
                                 .w = UI::Size::grow(),
                                 .h = UI::Size::fit(),
                                 .childDirection = UI::ChildDir::Grid,
                                 .childGap = 20,
                                 .padding = {8, 8, 12, 12},
                                 .hAlign = UI::Align::Center,
                                 .vAlign = UI::Align::Center},
                                [&] {
                                    for (const auto &project : recent) {
                                        b.element({.flags = UI::Flag::Focusable,
                                                   .w = UI::Size::fixed(300),
                                                   .h = UI::Size::fit(),
                                                   .padding = UI::Padding::axis(8, 12),
                                                   .hAlign = UI::Align::Center,
                                                   .vAlign = UI::Align::Center,
                                                   .color = {225, 225, 235, 255},
                                                   .style = UI::StyleId::ProjectButton,
                                                   .onClick = [project] {
                                                       SettingsManager::addRecentProject(project);
                                                       Unzip::filePath = OS::getScratchFolderLocation() + project;
                                                       MenuManager::projectPendingLoad = true;
                                                   }},
                                                  [&] {
                                                      const size_t slash = project.find_last_of('/');
                                                      const std::string shown = project.substr(slash == std::string::npos ? 0 : slash + 1);
                                                      b.text({.text = shown.substr(0, shown.size() - 4), .fontId = 1, .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                                                  });
                                    }
                                });
                  }
              });
    b.element({.padding = UI::Padding::axis(10, 3), .hAlign = UI::Align::End}, [&] {
        b.text({.text = version, .fontId = 1, .scale = 0.75, .color = {255, 255, 255, 255}, .hAlign = UI::Align::End});
    });
}
