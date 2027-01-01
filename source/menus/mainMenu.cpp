#include "mainMenu.hpp"
#include "filesystem.hpp"
#include "menuManager.hpp"
#include "news.hpp"
#include "newsMenu.hpp"
#include "os.hpp"
#include "projectSettings.hpp"
#include "projectTile.hpp"
#include "settings.hpp"
#include "types.hpp"
#include <replay.hpp>
#include <translation.hpp>
#include <unzip.hpp>
#include <version_config.h>

static std::string getPrereleaseVersion(const std::string &stageKey) {
    const std::string number = SE_VERSION_PRERELEASE_NUMBER;
    std::string versionStr = std::string(SE_VERSION_DISPLAY) + " " + TranslationManager::getTranslation(stageKey);
    if (!number.empty()) versionStr += " " + number;
    return versionStr;
}

static std::string getVersion() {
    std::string versionStr;
    switch (SE_VERSION_TYPE) {
    case SE_VERSION_TYPE_RELEASE:
        versionStr = TranslationManager::getTranslation("version.prefix.release") + " " + SE_VERSION_DISPLAY;
        break;
    case SE_VERSION_TYPE_BETA:
        versionStr = getPrereleaseVersion("version.stage.beta");
        break;
    case SE_VERSION_TYPE_ALPHA:
        versionStr = getPrereleaseVersion("version.stage.alpha");
        break;
    case SE_VERSION_TYPE_RELEASE_CANDIDATE:
        versionStr = getPrereleaseVersion("version.stage.releaseCandidate");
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
    for (const auto &name : SettingsManager::getRecentProjects()) {
        if (name.size() > 4 && FileSystem::fileExists(OS::getScratchFolderLocation() + name)) recentProjects.push_back({name, Unzip::findProjectIcon(name)});
        if (recentProjects.size() >= 3) break;
    }
    MenuManager::canChangeTabs = true;
    News::refresh();
}

void MainMenu::callback(UI::Builder &b) {
    if (News::tick()) b.dirty = true;
}

MainMenu::~MainMenu() {
}

void MainMenu::build(UI::Builder &b) {
#if defined(__NDS__) || defined(__PSP__) || defined(GAMECUBE) || defined(__3DS__) || defined(__PLAYDATE__)
    const std::string logoPath = "gfx/menu/logo.png";
#else
    const std::string logoPath = "gfx/menu/logo.svg";
#endif

#ifdef __PLAYDATE__
    const float logoScale = 1.0f / b.scale;
    const UI::Anim logoAnim = {};
#else
    const float logoScale = 1.25f;
    const UI::Anim logoAnim = {.pulse = 0.03f, .pulseHz = 0.5f};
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
                  .id = 0xF010,
              },
              [&] {
                  NewsUI::updateBanner(b);
                  b.element({.padding = {24, 24, 0, 10}, .hAlign = UI::Align::Center}, [&] {
                      b.image({
                          .imagePath = logoPath,
                          .scale = logoScale,
                          .anim = logoAnim,
                      });
                  });
                  b.element({.padding = {48, 48, 0, 44}, .hAlign = UI::Align::Center}, [&] {
                      b.text({
                          .text = splash,
                          .fontId = 0,
                          .scale = 1.0f,
                          .color = UI::Theme::palette.textOnCard,
                          .hAlign = UI::Align::Center,
                          .anim = {.pulse = 0.03f, .pulseHz = 1.0f, .swingDeg = 6.0f, .swingHz = 0.2f, .label = UI::Theme::palette.accent},
                      });
                  });

                  if (!recentProjects.empty()) {
                      b.text({.translation = "ui.menu.recentlyPlayed", .fontId = 0, .scale = 0.9f, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                      b.element({.flags = UI::Flag::EqualRowHeight,
                                 .w = UI::Size::grow(),
                                 .h = UI::Size::fit(),
                                 .childDirection = UI::ChildDir::Grid,
                                 .childGap = 20,
                                 .padding = {8, 8, 12, 12},
                                 .hAlign = UI::Align::Center,
                                 .vAlign = UI::Align::Center},
                                [&] {
                                    for (const auto &entry : recentProjects) {
                                        const std::string project = entry.first;
                                        const auto &iconPath = entry.second;
                                        const size_t slash = project.find_last_of('/');
                                        const std::string shown = project.substr(slash == std::string::npos ? 0 : slash + 1);
                                        ProjectTile::build(b, shown.substr(0, shown.size() - 4), iconPath, [project] {
                                            Replay::cancelPending();
                                            Replay::armRecording(false);
#ifdef __PLAYDATE__
                                            ProjectSettingsMenu::play(project);
#else
                                            SettingsManager::addRecentProject(project);
                                            Unzip::filePath = OS::getScratchFolderLocation() + project;
                                            MenuManager::projectPendingLoad = true;
#endif
                                        });
                                    }
                                });
                  }
              });
    if (!News::items().empty()) {
        b.element({.w = UI::Size::grow(), .hAlign = UI::Align::Center}, [&] {
            NewsUI::chevronButton(b, true, TranslationManager::getTranslation("ui.menu.news"), [] {
                MenuManager::changeMenu(MenuId::NewsMenu);
            });
        });
    }
    b.element({.padding = UI::Padding::axis(10, 3), .hAlign = UI::Align::End}, [&] {
        b.text({.text = version, .fontId = 1, .scale = 0.75, .color = UI::Theme::palette.text, .hAlign = UI::Align::End});
    });
}
