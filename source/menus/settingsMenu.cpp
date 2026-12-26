#include "settingsMenu.hpp"
#include "discord.hpp"
#include "input.hpp"
#include "memoryWarning.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "projectSettings.hpp"
#include "renderer.hpp"
#include "theme.hpp"
#include <algorithm>
#include <audiostack.hpp>
#include <filesystem.hpp>
#include <log.hpp>
#include <settings.hpp>
#include <string>
#include <translation.hpp>
#include <unordered_map>
#include <vector>

bool SettingsMenu::isToggled(const std::string &jsonKey) {
    return (json.contains(jsonKey) && json[jsonKey].is_boolean() && json[jsonKey].get<bool>());
}

bool SettingsMenu::isToggled(const std::string &jsonKey, bool defaultValue) {
    if (json.contains(jsonKey) && json[jsonKey].is_boolean()) return json[jsonKey].get<bool>();
    return defaultValue;
}

void SettingsMenu::toggle(UI::Builder &b, const std::string &jsonKey, const std::string &name, bool defaultValue, std::function<void(bool)> onChange) {

    bool toggled = defaultValue;
    if (json.contains(jsonKey) && json[jsonKey].is_boolean()) {
        toggled = json[jsonKey].get<bool>();
    }

    const UI::StyleId style = toggled ? UI::StyleId::TogglePressed : UI::StyleId::Toggle;

    b.element({.flags = UI::Flag::Focusable,
               .w = UI::Size::fit(),
               .h = UI::Size::fit(),
               .childDirection = UI::ChildDir::LeftRight,
               .childGap = 5,
               .padding = UI::Padding::axis(5, 5),
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::TransparentButton,
               .onClick = [jsonKey, toggled, onChange, &b, this] {
                   bool newState = !toggled;
                   this->json[jsonKey] = newState;
                   if (onChange) {
                       onChange(newState);
                   }
                   b.dirty = true;
               }},
              [&] {
                  b.element({
                      .w = UI::Size::fixed(48),
                      .h = UI::Size::fixed(32),
                      .style = style,
                      .id = static_cast<uint16_t>(0x8000 | (std::hash<std::string>{}(jsonKey) & 0x7FFF)),
                  });
                  b.text({.translation = name,
                          .color = UI::Theme::palette.text,
                          .hAlign = UI::Align::Start});
              });
}

// for toggles that aren't saved
void SettingsMenu::flagToggle(UI::Builder &b, const std::string &id, const std::string &name, bool value, std::function<void(bool)> onChange) {
    b.element({.flags = UI::Flag::Focusable,
               .w = UI::Size::fit(),
               .h = UI::Size::fit(),
               .childDirection = UI::ChildDir::LeftRight,
               .childGap = 5,
               .padding = UI::Padding::axis(5, 5),
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::TransparentButton,
               .onClick = [value, onChange, &b] {
                   if (onChange) onChange(!value);
                   b.dirty = true;
               }},
              [&] {
                  b.element({
                      .w = UI::Size::fixed(48),
                      .h = UI::Size::fixed(32),
                      .style = value ? UI::StyleId::TogglePressed : UI::StyleId::Toggle,
                      .id = static_cast<uint16_t>(0x8000 | (std::hash<std::string>{}(id) & 0x7FFF)),
                  });
                  b.text({.translation = name,
                          .color = UI::Theme::palette.text,
                          .hAlign = UI::Align::Start});
              });
}

void SettingsMenu::button(UI::Builder &b, const std::string &name, std::function<void()> onClick, bool fullWidth) {

    b.element({.flags = UI::Flag::Focusable,
               .w = fullWidth ? UI::Size::grow() : UI::Size::fit(),
               .h = UI::Size::fit(),
               .childDirection = UI::ChildDir::LeftRight,
               .childGap = 5,
               .padding = UI::Padding::all(8),
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::Button,
               .onClick = [&b, onClick] {
                   if (onClick) {
                       onClick();
                   }
                   b.dirty = true;
               }},
              [&] {
                  b.text({.translation = name,
                          .color = UI::Theme::palette.text,
                          .hAlign = fullWidth ? UI::Align::Start : UI::Align::Center});
              });
}

// not really a dropdown beacuse LAAAAAZZZYYY
void SettingsMenu::dropdown(UI::Builder &b, const std::string &jsonKey, const std::string &name, const std::vector<std::string> &options, const std::string &fallback, const std::string &translationPrefix) {
    if (options.size() < 2) return;

    std::string current = fallback;
    if (json.contains(jsonKey) && json[jsonKey].is_string())
        current = json[jsonKey].get<std::string>();

    size_t index = 0;
    const auto it = std::find(options.begin(), options.end(), current);
    if (it != options.end()) index = it - options.begin();
    else current = options[0];

    const std::string next = options[(index + 1) % options.size()];

    b.element({.flags = UI::Flag::Focusable,

               .childDirection = UI::ChildDir::LeftRight,
               .childGap = 10,
               .padding = UI::Padding::axis(5, 5),
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::TransparentButton,
               .onClick = [this, &b, jsonKey, next] {
                   json[jsonKey] = next;
                   b.dirty = true;
               }},
              [&] {
                  b.text({.translation = name,
                          .color = UI::Theme::palette.text});
                  b.element({
                                .w = UI::Size::fit(),
                                .h = UI::Size::fit(),
                                .padding = UI::Padding::all(5),
                                .style = UI::StyleId::Button,
                            },
                            [&] {
                                b.text({
                                    .text = translationPrefix.empty() ? current : TranslationManager::getTranslation(translationPrefix + current),
                                    .fontId = 1,
                                    .color = UI::Theme::palette.text,
                                    .hAlign = UI::Align::Center,
                                });
                            });
                  b.text({
                      .text = std::to_string(index + 1) + " / " + std::to_string(options.size()),
                      .fontId = 1,
                      .scale = 0.95,
                      .color = UI::Theme::palette.text,

                  });
              });
}

void SettingsMenu::section(UI::Builder &b, const std::string &name) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .childDirection = UI::ChildDir::UpDown,
                  .childGap = 5,
              },
              [&] {
                  b.text({.translation = name, .scale = 1.15, .color = UI::Theme::palette.text});
                  b.element({
                      .w = UI::Size::grow(),
                      .h = UI::Size::fixed(2),
                      .color = UI::Theme::palette.text,
                  });
              });
}

static bool isWindowingCompatible(const std::string &renderer, const std::string &windowing) {
    static const std::unordered_map<std::string, std::vector<std::string>> table = {
        {"Direct3D 9", {"Windows Native"}},
        {"Metal", {"macOS Native"}},
        {"GDI", {"Windows Native"}},
        {"OpenGL Core", {"SDL3", "SDL2", "SDL1", "GLFW", "Windows Native", "macOS Native"}},
        {"OpenGL Legacy", {"SDL3", "SDL2", "SDL1", "GLFW", "Windows Native"}},
        {"SDL3", {"SDL3"}},
        {"SDL2", {"SDL2"}},
        {"SDL1", {"SDL1"}},
        {"Xbox", {"Xbox"}},
        {"Xbox 360", {"Xbox 360"}},
        {"GX2", {"Wii U"}},
        {"Citro2D", {"3DS"}},
        {"GL2D", {"NDS"}},
        {"Flatland", {"Flatland"}},
    };
    const auto it = table.find(renderer);
    if (it == table.end()) return true;
    return std::find(it->second.begin(), it->second.end(), windowing) != it->second.end();
}

static void removeHeadless(std::vector<std::string> &list) {
    list.erase(std::remove(list.begin(), list.end(), "Headless"), list.end());
}

static long disposableCacheSize(bool *cancel = nullptr) {
    const std::string cache = OS::getScratchFolderLocation() + "cache/";
    const long total = FileSystem::getDirectorySize(cache, cancel);
    if (cancel && *cancel) return total;
    const long saves = FileSystem::getDirectorySize(cache + "savestates/", cancel);
    return std::max(0L, total - saves);
}

GlobalSettingsMenu::GlobalSettingsMenu() {
    json = SettingsManager::getConfigSettings();
    loadedJson = json.clone();
    rendererList = Render::getAvailableRenderers();
    windowingList = WindowSE::getAvailableWindowingBackends();
    audioEngineList = SoundPlayer::getAvailableAudioBackends();
    removeHeadless(rendererList);
    removeHeadless(windowingList);
    removeHeadless(audioEngineList);
}

GlobalSettingsMenu::~GlobalSettingsMenu() {
    stopCacheScan();
    SettingsManager::saveConfigChanges(json, loadedJson);
    Input::reloadControllerDeadzone();
}

void GlobalSettingsMenu::cacheScanThread(void *arg) {
    auto *self = static_cast<GlobalSettingsMenu *>(arg);
    self->cacheBytes = disposableCacheSize(&self->cacheCancel);
    self->mutex.lock();
    self->cacheState = 2;
    self->mutex.unlock();
}

void GlobalSettingsMenu::startCacheScan() {
    stopCacheScan();
    mutex.init();
    cacheSize = "...";
    cacheCancel = false;
    cacheState = 1;
    if (thread.create(cacheScanThread, this, 0x15000, 0, -1, "CacheSize")) {
        threadStarted = true;
    } else {
        cacheState = 0;
        cacheSize = FileSystem::formatFilesize(disposableCacheSize());
    }
}

void GlobalSettingsMenu::stopCacheScan() {
    if (!threadStarted) return;
    cacheCancel = true;
    thread.join();
    threadStarted = false;
    cacheState = 0;
}

void GlobalSettingsMenu::changeProjectPath() {
    std::string projectsPath = json.contains("ProjectsPath") && json["ProjectsPath"].is_string() ? json["ProjectsPath"].get<std::string>() : OS::getScratchFolderLocation();

#if defined(USE_LIBDLGMOD)
    // FIXME: Translate this into every localization supported by SE!
    const char *folder_picker_dialog_titlebar_caption = "Select a custom path to load *.sb3 Scratch project files...";

#if (defined(_WIN32) || defined(_WIN64)) && !defined(__XBOX__) || defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__) && !defined(WEBOS) && !defined(LIBRETRO)) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))

    std::string newPathGui = get_directory_alt(folder_picker_dialog_titlebar_caption, "");

#if (defined(_WIN32) || defined(_WIN64)) && !defined(__XBOX__)
    std::replace(newPathGui.begin(), newPathGui.end(), '\\', '/'); // Normalize path separators
#endif

    const std::string newPath = ((newPathGui.empty()) ? ((!hasdeps()) ? Input::openSoftwareKeyboard(projectsPath.c_str()) : projectsPath) : newPathGui);

#endif

    applyProjectPath(newPath.empty() ? projectsPath : newPath);

#else

    Input::requestText(projectsPath, [this, projectsPath](const std::string &answer) { applyProjectPath(answer.empty() ? projectsPath : answer); }, projectsPath);

#endif
}

void GlobalSettingsMenu::applyProjectPath(const std::string &path) {
    json["ProjectsPath"] = path;

    // uhhh what do these do? are these even needed in new UI? err
    OS::customProjectsPath = nullptr;
    OS::loadedSettings = false;
}

void GlobalSettingsMenu::callback(UI::Builder &b) {
    if (!cacheRequested) {
        cacheRequested = true;
        startCacheScan();
    }
    mutex.lock();
    if (cacheState == 2) {
        thread.join();
        threadStarted = false;
        cacheSize = FileSystem::formatFilesize(cacheBytes);
        cacheState = 0;
        b.dirty = true;
    }
    mutex.unlock();
}

void GlobalSettingsMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 5},
              },
              [&] {
                  b.text({.translation = "ui.menu.settings", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});

                  b.element({.flags = UI::Flag::ScrollY,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::UpDown,
                             .childGap = 20,
                             .hAlign = UI::Align::Start,
                             .id = 0xF020},
                            [&] {
                                section(b, "ui.menu.menu");

#if !defined(__3DS__) && !defined(__PSP__) && !defined(VITA) && !defined(WII) && !defined(__SWITCH__) && !defined(__WIIU__)

                                button(b, "ui.menu.exit", [&] {
                                    OS::toExit = true;
                                    return;
                                });
#endif

                                button(b, "ui.settings.language", [&] {
                                    MenuManager::changeMenu(MenuId::LanguageMenu);
                                    return;
                                });

#if !defined(__3DS__) && !defined(__NDS__) && !defined(VITA) && !defined(__PSP__) && !defined(__PLAYDATE__)
                                button(b, "ui.settings.safeArea", [&] {
                                    MenuManager::canChangeTabs = false;
                                    MenuManager::changeMenu(MenuId::SafeAreaMenu);
                                    return;
                                });
#endif

                                toggle(b, "EnableAudio", "ui.settings.audio", true, [](bool enabled) {
                                    Mixer::setAudioEnabled(enabled);
                                    if (enabled) MenuManager::initMenuMusic();
                                    else MenuManager::deinitMenuMusic();
                                });

                                toggle(b, "MenuMusic", "ui.settings.music", true, [](bool enabled) {
                                    if (enabled) MenuManager::initMenuMusic();
                                    else MenuManager::deinitMenuMusic();
                                });

                                toggle(b, "SeasonalFeatures", "ui.settings.seasonal", true);

                                if (OS::getScratchFolderLocation() != OS::getConfigFolderLocation()) {
                                    toggle(b, "UseProjectsPath", "ui.settings.path", false);
                                    if (isToggled("UseProjectsPath")) {
                                        button(b, "ui.settings.changePath", [&] {
                                            changeProjectPath();
                                        });
                                    }
                                }

                                b.element({
                                              .w = UI::Size::fit(),
                                              .h = UI::Size::fit(),
                                          },
                                          [&] {
                                              b.text({
                                                  .text = {"Cache size: " + cacheSize},
                                                  .fontId = 1,
                                                  .scale = 0.75,
                                                  .color = UI::Theme::palette.text,
                                              });

                                              button(b, "ui.settings.cache", [&] {
                                                  stopCacheScan();
                                                  const std::string cachePath = OS::getScratchFolderLocation() + "cache/";
                                                  const auto entries = FileSystem::listDirectory(cachePath);
                                                  bool failed = !entries.has_value();
                                                  if (entries.has_value())
                                                      for (const std::string &entry : entries.value()) {
                                                          if (entry == "savestates") continue;
                                                          const std::string path = cachePath + entry;
                                                          if (FileSystem::isDirectory(path)) {
                                                              if (!FileSystem::removeDirectory(path).has_value()) failed = true;
                                                          } else FileSystem::removeFile(path);
                                                      }
                                                  if (!FileSystem::createDirectory(cachePath).has_value() || failed) {
                                                      Log::logCritical("Failed to clear cache.", false);
                                                      startCacheScan();
                                                  } else {
                                                      startCacheScan();
                                                  }
                                              });
                                          });

                                button(b, "ui.settings.saveStateManager", [] { MenuManager::changeMenu(MenuId::SaveStateManagerMenu); }, true);

                                section(b, "ui.menu.project");

                                button(b, "ui.settings.overlay", [&] {
                                    MenuManager::changeMenu(MenuId::OverlayMenu);
                                    return;
                                });

                                button(b, "ui.settings.projectDefaults", [&] {
                                    MenuManager::unloadMenu(MenuId::ProjectSettingsMenu);
                                    MenuManager::loadedMenus[MenuId::ProjectSettingsMenu] = std::make_unique<ProjectSettingsMenu>();
                                    MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
                                    return;
                                });

                                toggle(b, "EnableUsername", "ui.settings.username", false);
                                if (isToggled("EnableUsername")) {
                                    button(b, "ui.settings.name", [this] {
                                        const std::string username = json.contains("Username") && json["Username"].is_string() ? json["Username"].get<std::string>() : "";
                                        Input::requestText(username, [this, username](const std::string &newUsername) {
                                            std::string result = username;
                                            // You could also use regex here, Idk what would be more sensible
                                            // std::regex_match(s, std::regex("(?=.*[A-Za-z0-9_])[A-Za-z0-9_ ]+"))
                                            if (newUsername.length() <= 9) {
                                                bool hasNonSpace = false;
                                                for (char c : newUsername) {
                                                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
                                                        hasNonSpace = true;
                                                    } else if (!std::isspace(static_cast<unsigned char>(c))) {
                                                        break;
                                                    }
                                                }
                                                if (hasNonSpace) result = newUsername;
                                            }
                                            json["Username"] = result; }, username);
                                    });
                                }
#ifdef ENABLE_DECTALK
#ifdef DECTALK_USE_KONTALK
                                toggle(b, "UseDectalk", "ui.settings.kontalk", false);
#else
                                toggle(b, "UseDectalk", "ui.settings.dectalk", false);
#endif
#endif

                                if (rendererList.size() >= 2 || windowingList.size() >= 2 || audioEngineList.size() >= 2) {
                                    section(b, "ui.menu.advanced");

                                    dropdown(b, "Renderer", "ui.settings.renderer", rendererList, RendererNames[static_cast<uint8_t>(Render::currentRenderer)]);

                                    std::string selectedRenderer = RendererNames[static_cast<uint8_t>(Render::currentRenderer)];
                                    if (json.contains("Renderer") && json["Renderer"].is_string())
                                        selectedRenderer = json["Renderer"].get<std::string>();
                                    std::vector<std::string> compatibleWindowing;
                                    for (const auto &w : windowingList)
                                        if (isWindowingCompatible(selectedRenderer, w)) compatibleWindowing.push_back(w);
                                    std::string selectedWindowing = WindowingBackendNames[static_cast<uint8_t>(WindowSE::currentWindowingBackend)];
                                    if (json.contains("Windowing") && json["Windowing"].is_string())
                                        selectedWindowing = json["Windowing"].get<std::string>();
                                    if (!compatibleWindowing.empty() &&
                                        std::find(compatibleWindowing.begin(), compatibleWindowing.end(), selectedWindowing) == compatibleWindowing.end())
                                        json["Windowing"] = compatibleWindowing[0];
                                    dropdown(b, "Windowing", "ui.settings.windowing", compatibleWindowing, WindowingBackendNames[static_cast<uint8_t>(WindowSE::currentWindowingBackend)]);
                                    dropdown(b, "AudioEngine", "ui.settings.audioEngine", audioEngineList, AudioBackendNames[static_cast<uint8_t>(SoundPlayer::currentSoundBackend)]);
                                }
#ifdef PLATFORM_HAS_CONTROLLER
                                dropdown(b, "ControllerDeadzone", "ui.settings.controllerDeadzone", {"10%", "20%", "30%", "40%", "50%", "60%"}, "30%");
#endif
                                section(b, "ui.menu.other");

#ifdef ENABLE_DISCORD_RPC
                                toggle(b, "DiscordPresence", "ui.settings.discord", true, [](bool newState) {
                                    Discord::setEnabled(newState);
                                });
#endif
                                toggle(b, "MemoryShowFreeHeap", "ui.settings.memoryFreeHeap", false, [](bool newState) {
                                    MemoryWarning::setShowFreeHeap(newState);
                                });
                            });
              });
}
