#include "projectSettings.hpp"
#include "controlsMenu.hpp"
#include "filesystem.hpp"
#include "groupPickerMenu.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "projectMenu.hpp"
#include "replaysMenu.hpp"
#include "settings.hpp"
#include "unpackMenu.hpp"
#include <log.hpp>
#include <replay.hpp>
#include <unzip.hpp>
#ifdef ENABLE_DOWNLOAD
#include "downloadMenu.hpp"
#include "downloadSheetMenu.hpp"
#include <net/http.hpp>
#include <renderer.hpp>
#include <window.hpp>
#endif

ProjectSettingsMenu::ProjectSettingsMenu() : editingDefaults(true) {
    json = SettingsManager::getProjectDefaults();
}

void ProjectSettingsMenu::saveDefaults() {
    SettingsManager::saveProjectDefaults(json);
    const auto it = MenuManager::loadedMenus.find(MenuId::GlobalSettingsMenu);
    if (it != MenuManager::loadedMenus.end() && it->second) static_cast<GlobalSettingsMenu *>(it->second.get())->json["ProjectDefaults"] = json;
}

bool ProjectSettingsMenu::fallbackBool(const std::string &key, bool builtIn) {
    if (!editingDefaults && userDefaults.contains(key) && userDefaults[key].is_boolean()) return userDefaults[key].get<bool>();
    return builtIn;
}

std::string ProjectSettingsMenu::fallbackString(const std::string &key, const std::string &builtIn) {
    if (!editingDefaults && userDefaults.contains(key) && userDefaults[key].is_string()) return userDefaults[key].get<std::string>();
    return builtIn;
}

ProjectSettingsMenu::ProjectSettingsMenu(const std::string &projectPath) {
    Replay::armRecording(false);
    userDefaults = SettingsManager::getProjectDefaults();
    json = SettingsManager::getProjectSettings(projectPath.substr(0, projectPath.size() - 4));
    loadedSettings = json.dump();
    this->projectPath = projectPath;
    fileSize = FileSystem::formatFilesize(FileSystem::getFileSize(OS::getScratchFolderLocation() + projectPath));

    hasCachedIcon = !Unzip::findCachedIcon(projectPath).empty();

    const std::string unpackedPath = Unzip::unpackedFolderFor(projectPath);
    hasUnpackedCopy = FileSystem::fileExists(unpackedPath) &&
                      !FileSystem::fileExists(unpackedPath + "/.unpacking") &&
                      FileSystem::fileModifiedTime(OS::getScratchFolderLocation() + projectPath) <= FileSystem::fileModifiedTime(unpackedPath);
}

ProjectSettingsMenu::~ProjectSettingsMenu() {
#ifdef ENABLE_DOWNLOAD
    if (originStarted) {
        originMutex.lock();
        originClosing = true;
        originMutex.unlock();
        originThread.join();
    }
#endif
    if (editingDefaults) {
        saveDefaults();
        return;
    }
    if (!deleted && json.dump() != loadedSettings) SettingsManager::saveProjectSettings(json, projectPath.substr(0, projectPath.size() - 4));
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
        .color = UI::Theme::palette.text,
    });
}

bool ProjectSettingsMenu::unpackByDefault() const {
    const bool isSb3 = projectPath.size() >= 4 && projectPath.compare(projectPath.size() - 4, 4, ".sb3") == 0;
#if defined(__PLAYDATE__)
    return isSb3;
#else
    return Unzip::unpacksByDefault() && (editingDefaults || isSb3);
#endif
}

void ProjectSettingsMenu::play(const std::string &projectPath) {
    ProjectSettingsMenu settings(projectPath);
    settings.launch(settings.fallbackBool("unpack", settings.unpackByDefault()));
}

void ProjectSettingsMenu::launch(bool unpackDefault) {
    SettingsManager::addRecentProject(projectPath);
    if (isToggled("unpack", unpackDefault)) {
        MenuManager::unloadMenu(MenuId::UnpackMenu);
        MenuManager::loadedMenus[MenuId::UnpackMenu] = std::make_unique<UnpackMenu>(projectPath);
        MenuManager::changeMenu(MenuId::UnpackMenu);
        return;
    }
    Unzip::filePath = OS::getScratchFolderLocation() + projectPath;
    MenuManager::projectPendingLoad = true;
}

void ProjectSettingsMenu::goBack() {
    if (editingDefaults) saveDefaults();
    MenuManager::changeMenu(parent());
}

void ProjectSettingsMenu::deleteProject() {
    if (!Unzip::deleteProject(projectPath)) {
        Log::logError("Failed to delete project: " + projectPath);
        deleteFailed = true;
        confirmingDelete = false;
        return;
    }
    deleted = true;

    const auto projectMenu = MenuManager::loadedMenus.find(MenuId::ProjectMenu);
    if (projectMenu != MenuManager::loadedMenus.end()) static_cast<ProjectMenu *>(projectMenu->second.get())->refresh();
#ifdef ENABLE_DOWNLOAD
    const auto downloadMenu = MenuManager::loadedMenus.find(MenuId::DownloadMenu);
    if (downloadMenu != MenuManager::loadedMenus.end()) static_cast<DownloadMenu *>(downloadMenu->second.get())->refreshInstalled();
#endif
    MenuManager::unloadMenu(MenuId::MainMenu);
    MenuManager::changeMenu(MenuId::ProjectMenu);
}

#ifdef ENABLE_DOWNLOAD
void ProjectSettingsMenu::originMain(void *self) { static_cast<ProjectSettingsMenu *>(self)->runOriginCheck(); }

void ProjectSettingsMenu::runOriginCheck() {
    std::optional<RemoteProject> latest;
    if (ProjectSource *source = ProjectSources::find(origin->source)) {
        Http::Session session;
        NetContext net{session, [this] {
                           originMutex.lock();
                           const bool closing = originClosing;
                           originMutex.unlock();
                           return closing;
                       }};
        latest = source->lookup(origin->id, net);
    }

    originMutex.lock();
    originLatest = std::move(latest);
    originDone = true;
    originMutex.unlock();
}

void ProjectSettingsMenu::loadOrigin() {
    originLoaded = true;
    if (editingDefaults) return;
    origin = InstallIndex::findByPath(projectPath);
    if (!origin || !ProjectSources::find(origin->source)) return;

    originMutex.init();
    originStarted = true;
    if (!originThread.create(originMain, this, 128 * 1024, 1, -1, "projectOrigin")) runOriginCheck();
    MenuManager::builder.dirty = true;
}

bool ProjectSettingsMenu::updateAvailable() const {
    return !originStarted && origin && originLatest && InstallIndex::isNewer(originLatest->updated, origin->updated);
}

void ProjectSettingsMenu::openUpdate() {
    if (!originLatest) return;
    if (json.dump() != loadedSettings) {
        SettingsManager::saveProjectSettings(json, projectPath.substr(0, projectPath.size() - 4));
        loadedSettings = json.dump();
    }
    MenuManager::unloadMenu(MenuId::DownloadSheetMenu);
    MenuManager::loadedMenus[MenuId::DownloadSheetMenu] = std::make_unique<DownloadSheetMenu>(*originLatest, true);
    MenuManager::changeMenu(MenuId::DownloadSheetMenu);
}
#endif

void ProjectSettingsMenu::callback(UI::Builder &b) {
#ifdef ENABLE_DOWNLOAD
    if (!originLoaded) loadOrigin();
    if (originStarted) {
        originMutex.lock();
        const bool finished = originDone;
        originMutex.unlock();
        if (finished) {
            originThread.join();
            originStarted = false;
            b.dirty = true;
        }
    }
#endif
    if (MenuManager::backPressed()) goBack();
}

void ProjectSettingsMenu::build(UI::Builder &b) {

#if defined(__NDS__) || defined(__3DS__) || defined(__PSP__) || defined(__PLAYDATE__)
    constexpr bool collisionHard = false;
#else
    constexpr bool collisionHard = true;
#endif
    const bool unpackHard = unpackByDefault();
#ifdef __PLAYDATE__
    constexpr bool svgHard = false;
#else
    const bool svgHard = unpackHard;
#endif
#if defined(__NDS__) || defined(GAMECUBE) || defined(__PSP__) || defined(__XBOX__)
    const bool ramHard = false;
#elif defined(__3DS__)
    const bool ramHard = OS::isEnhancedPlatform();
#else
    const bool ramHard = true;
#endif

#if defined(__NDS__) || defined(GAMECUBE)
    const std::string runtimeHard = "interpreter";
#elif defined(SE_JIT) && !defined(__PLAYDATE__) && !defined(__PSP__) // bytecode is faster on PD fsr, and JIT crashes on PSP
    const std::string runtimeHard = "jit";
#else
    const std::string runtimeHard = "bytecode";
#endif

    const bool collisionDefault = fallbackBool("accurateCollision", collisionHard);
    const bool unpackDefault = fallbackBool("unpack", unpackHard);
    const bool ramDefault = fallbackBool("sb3InRam", ramHard);
    const bool svgDefault = fallbackBool("highQualitySvgs", svgHard);
    const bool penDefault = fallbackBool("accuratePen", true);
    const bool warpDefault = fallbackBool("warpTimer", true);
    const bool overlayDefault = fallbackBool("debugVars", false);
    const std::string runtimeDefault = fallbackString("runtime", runtimeHard);
    const std::string textureQualDefault = fallbackString("textureQuality", Scratch::defaultTextureQuality);
    const bool cacheDefault = fallbackBool("imageCache", true);

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 5},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.translation = editingDefaults ? "ui.settings.projectDefaults" : "ui.menu.project", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  button(b, "ui.action.back", [this] { goBack(); });

                  b.element({.flags = UI::Flag::ScrollY,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::UpDown,
                             .childGap = 20,
                             .hAlign = UI::Align::Start,
                             .id = 0xF022},
                            [&] {
#ifdef ENABLE_DOWNLOAD
                                if (updateAvailable()) {
                                    b.element({.w = UI::Size::grow(), .hAlign = UI::Align::Center}, [&] {
                                        b.element({.w = UI::Size::fit(),
                                                   .childDirection = UI::ChildDir::LeftRight,
                                                   .childGap = 12,
                                                   .padding = UI::Padding::axis(14, 8),
                                                   .vAlign = UI::Align::Center,
                                                   .color = UI::Theme::palette.banner},
                                                  [&] {
                                                      b.text({.translation = "ui.download.updateAvailable", .fontId = 1, .color = UI::Theme::palette.textOnCard});
                                                      b.element({.flags = UI::Flag::Focusable,
                                                                 .w = UI::Size::fit(),
                                                                 .h = UI::Size::fit(),
                                                                 .padding = UI::Padding::axis(12, 6),
                                                                 .hAlign = UI::Align::Center,
                                                                 .vAlign = UI::Align::Center,
                                                                 .style = UI::StyleId::BannerButton,
                                                                 .onClick = [this] { openUpdate(); }},
                                                                [&] {
                                                                    b.text({.translation = "ui.download.update", .fontId = 1, .color = UI::Theme::palette.textOnCard});
                                                                });
                                                  });
                                    });
                                }
#endif
                                if (!editingDefaults) {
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
                                                      Replay::cancelPending();
                                                      launch(unpackDefault);
                                                  },
                                              },
                                              [&] {
                                                  b.text({
                                                      .translation = "ui.menu.play",
                                                      .color = UI::Theme::palette.text,
                                                      .hAlign = UI::Align::Center,
                                                  });
                                              });

                                    section(b, "ui.menu.info");

                                    info(b, projectPath);
                                    info(b, fileSize);
#ifdef ENABLE_DOWNLOAD
                                    if (origin) {
                                        if (ProjectSource *source = ProjectSources::find(origin->source)) {
                                            const std::string url = source->projectUrl(origin->id);
                                            info(b, TranslationManager::getTranslation("ui.download.downloadedFrom") + " " + source->name());
                                            info(b, url);
                                            const Renderer *renderer = Render::getGlobalRenderer();
                                            if (renderer && renderer->window && renderer->window->canOpenURL()) button(b, "ui.download.openInBrowser", [url] { Render::getGlobalRenderer()->window->openURL(url); });
                                        }
                                    }
#endif
                                }

                                if (!editingDefaults) {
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

                                    if (hasCachedIcon) {
                                        button(b, "ui.settings.clearIcon", [this] {
                                            Unzip::clearCachedIcon(projectPath);
                                            hasCachedIcon = false;
                                        });
                                    }

                                    button(b, "ui.replays.open", [this, unpackHard] {
                                        MenuManager::unloadMenu(MenuId::ReplaysMenu);
                                        MenuManager::loadedMenus[MenuId::ReplaysMenu] = std::make_unique<ReplaysMenu>(projectPath, [this, unpackHard] { launch(fallbackBool("unpack", unpackHard)); });
                                        MenuManager::changeMenu(MenuId::ReplaysMenu);
                                    });

                                    section(b, "ui.menu.projectSettings"); // no double title
                                }

                                if (!editingDefaults && Input::hasConnectedGamepad()) {
                                    button(b, "ui.settings.controls", [&] {
                                        MenuManager::unloadMenu(MenuId::ControlsMenu);
                                        MenuManager::loadedMenus[MenuId::ControlsMenu] = std::make_unique<ControlsMenu>(projectPath, json);
                                        MenuManager::changeMenu(MenuId::ControlsMenu);
                                        return;
                                    });
                                }

#if defined(PLATFORM_HAS_TOUCH) && !defined(PLATFORM_HAS_MOUSE) && !defined(__3DS__) && !defined(__NDS__)
                                dropdown(b, "onScreenControls", "ui.settings.onScreenControls", {"auto", "on", "off"}, fallbackString("onScreenControls", "auto"));
#endif

#if !defined(PLATFORM_HAS_MOUSE) && !defined(PLATFORM_HAS_TOUCH)
                                toggle(b, "mouseMode", "ui.settings.mouseMode", fallbackBool("mouseMode", true));
#endif

#ifdef __PLAYDATE__
                                dropdown(b, "crankMode", "ui.settings.crank", {"none", "horizontal", "vertical", "both"}, fallbackString("crankMode", "none"), "ui.settings.crank.");
                                dropdown(b, "ditherMode", "ui.settings.dither", {"bayer", "bayer4", "diffusion", "threshold"}, fallbackString("ditherMode", "bayer"), "ui.settings.dither.");
                                dropdown(b, "ditherLevel", "ui.settings.ditherLevel", {"darkest", "darker", "normal", "lighter", "lightest"}, fallbackString("ditherLevel", "normal"), "ui.settings.ditherLevel.");
#endif

                                toggle(b, "debugVars", "ui.settings.debugOverlay", overlayDefault);
#if defined(__3DS__) || defined(__NDS__)
                                toggle(b, "bottomScreen", "ui.settings.bottom", fallbackBool("bottomScreen", false));
#endif

                                toggle(b, "unpack", hasUnpackedCopy ? "ui.settings.useUnpacked" : "ui.settings.unpack", unpackDefault);

                                dropdown(b, "runtime", "ui.settings.runtime", getRuntimeBackends(), runtimeDefault);
#ifdef SE_SLJIT_SOFT_F64
                                toggle(b, "accurateFloats", "ui.settings.accurateFloats", false);
#endif

#if defined(__NDS__) || defined(__PLAYDATE__) || defined(__XBOX360__) // only one pixel format to pick from
                                dropdown(b, "textureQuality", "ui.settings.textureQuality", {"Low", "Medium", "High"}, textureQualDefault);
#else
                                dropdown(b, "textureQuality", "ui.settings.textureQuality", {"Low", "Medium", "High", "Smart"}, textureQualDefault);
#endif

                                toggle(b, "imageCache", "ui.settings.imageCache", cacheDefault);

                                toggle(b, "highQualitySvgs", "ui.settings.svg", svgDefault);

                                toggle(b, "accuratePen", "ui.settings.penMode", penDefault);

                                toggle(b, "accurateCollision", "ui.settings.collisionMode", collisionDefault);

                                toggle(b, "warpTimer", "ui.settings.warp", warpDefault);

                                if (!editingDefaults) flagToggle(b, "recordReplay", "ui.settings.recordReplay", Replay::recordingArmed(), [](bool on) { Replay::armRecording(on); });

                                if (!isToggled("unpack", unpackDefault))
                                    toggle(b, "sb3InRam", "ui.settings.keepProjectInRam", ramDefault);

                                if (!editingDefaults) {
                                    button(b, confirmingDelete ? "ui.action.confirmDelete" : "ui.menu.deleteProject", [this] {
                                        if (!confirmingDelete) {
                                            confirmingDelete = true;
                                            return;
                                        }
                                        deleteProject();
                                    });
                                    if (deleteFailed) b.text({.translation = "ui.menu.deleteFailed", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textError});
                                }
                            });
              });
}
