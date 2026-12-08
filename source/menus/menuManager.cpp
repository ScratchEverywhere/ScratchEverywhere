#include "menuManager.hpp"
#include "ingameMenu.hpp"
#include "inputHandler.hpp"
#include "keyboard.hpp"
#include "languageMenu.hpp"
#include "loadingMenu.hpp"
#include "mainMenu.hpp"
#include "newsMenu.hpp"
#include "pauseMenu.hpp"
#include "projectMenu.hpp"
#include "projectSettings.hpp"
#include "renderer.hpp"
#include "safeAreaMenu.hpp"
#include "settings.hpp"
#include "settingsMenu.hpp"
#include "theme.hpp"
#include "types.hpp"
#include <algorithm>
#include <audio.hpp>
#include <audiostack.hpp>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <downloader.hpp>
#include <filesystem.hpp>
#include <log.hpp>
#include <memory>
#include <os.hpp>
#include <seasonal.hpp>
#include <unzip.hpp>

bool MenuManager::isProjectLoaded = false;
bool MenuManager::projectPendingLoad = false;
bool MenuManager::menuMusicFailed = false;
bool MenuManager::canChangeTabs = true;
MenuId MenuManager::lastMenu = MenuId::None;
MenuId MenuManager::currentMenu = MenuId::None;
MenuId MenuManager::toUnload = MenuId::None;
std::unordered_map<MenuId, std::unique_ptr<Menu>> MenuManager::loadedMenus;
UI::Builder MenuManager::builder = {};
std::unique_ptr<UI::Pool> MenuManager::elements;

#ifdef __NDS__
static const std::string defaultMusicPath = "gfx/nds/mm_ds.wav";
#else
static const std::string defaultMusicPath = "gfx/menu/mm_splash.ogg";
#endif

#if defined(ENABLE_AUDIO) && defined(ENABLE_DOWNLOAD) && !defined(NO_VORBIS) && !defined(__NDS__)
#define SE_SEASONAL_MUSIC
static const std::string seasonalMusicUrl = "https://odysea.us.to/assets/audio/se_mm_seasonal.ogg";
#endif

constexpr uint32_t slideMs = 350;
constexpr uint16_t stageScrollId = 0xF001;
constexpr float menuBarHeight = 50;

static struct {
    bool active = false;
    MenuId upper = MenuId::None, lower = MenuId::None;
    bool towardsLower = false;
    uint32_t startMs = 0;
} slide;

static uint32_t nowMs() {
    return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

static int slideIndexOf(MenuId id) {
    const auto it = MenuManager::loadedMenus.find(id);
    return it == MenuManager::loadedMenus.end() ? -1 : it->second->slideIndex();
}

static void startSlide(MenuId from, MenuId to) {
    const int fromIndex = slideIndexOf(from), toIndex = slideIndexOf(to);
    slide.active = fromIndex >= 0 && toIndex >= 0 && fromIndex != toIndex;
    if (!slide.active) return;
    slide.towardsLower = toIndex > fromIndex;
    slide.upper = slide.towardsLower ? from : to;
    slide.lower = slide.towardsLower ? to : from;
    slide.startMs = nowMs();
}

static std::string musicPath = defaultMusicPath;
static bool musicOnDisk = false;
static double seasonalStartSeconds = 0.0; // where the stream started next should begin (only set right after switching tracks)

#ifdef SE_SEASONAL_MUSIC
static std::string seasonalMusicFile() { return OS::getScratchFolderLocation() + "assets/mm_seasonal.ogg"; }
static bool seasonalDownloadStarted = false;
#endif

static void useDefaultMusic() {
    musicPath = defaultMusicPath;
    musicOnDisk = false;
}

void MenuManager::initMenuMusic() {
#ifdef ENABLE_AUDIO
    menuMusicFailed = false;
    useDefaultMusic();

#ifdef SE_SEASONAL_MUSIC
    if (Seasonal::isChristmas()) {
        const std::string file = seasonalMusicFile();
        if (FileSystem::fileExists(file)) {
            musicPath = file;
            musicOnDisk = true;
        } else if (!seasonalDownloadStarted && DownloadManager::init()) {
            seasonalDownloadStarted = true;
            DownloadManager::addDownload(seasonalMusicUrl, file + ".part");
        }
    }
#endif

    auto settings = SettingsManager::getConfigSettings();
    if (!(settings.contains("MenuMusic") && settings["MenuMusic"].is_boolean() && !settings["MenuMusic"].get<bool>())) {
        SoundStream *strm = new SoundStream(musicPath, false, musicOnDisk);
        if (strm->error.has_value() && musicOnDisk) {
            Log::log(strm->error.value());
            delete strm;
#ifdef SE_SEASONAL_MUSIC
            std::remove(seasonalMusicFile().c_str());
#endif
            useDefaultMusic();
            strm = new SoundStream(musicPath);
        }
        if (strm->error.has_value()) {
            Log::log(strm->error.value());
            delete strm;
            menuMusicFailed = true;
        } else
            Mixer::setAutoClean(musicPath, true);
    } else menuMusicFailed = true;
#endif
}

void MenuManager::deinitMenuMusic() {
    menuMusicFailed = true;
    Mixer::stopSound(musicPath);
}

void MenuManager::tickMenuMusic() {
#ifdef ENABLE_AUDIO
#ifdef SE_SEASONAL_MUSIC
    if (seasonalDownloadStarted && !menuMusicFailed) {
        const std::string file = seasonalMusicFile();
        if (const auto item = DownloadManager::getDownloaded(seasonalMusicUrl)) {
            seasonalDownloadStarted = false;
            DownloadManager::removeFromMemory(seasonalMusicUrl);
            if (item->success) {
                FileSystem::renameFile(file + ".part", file);
                if (FileSystem::fileExists(file)) {
                    seasonalStartSeconds = Mixer::getSoundPosition(musicPath);
                    Mixer::stopSound(musicPath);
                    musicPath = file;
                    musicOnDisk = true;
                }
            } else {
                Log::log("Seasonal menu music unavailable: " + item->error);
                std::remove((file + ".part").c_str());
            }
        }
    }
#endif
    if (!menuMusicFailed && !Mixer::isSoundPlaying(musicPath)) {
        const double startSeconds = seasonalStartSeconds;
        seasonalStartSeconds = 0.0;
        SoundStream *strm = new SoundStream(musicPath, false, musicOnDisk, startSeconds);
        if (strm->error.has_value()) {
            Log::log(strm->error.value());
            delete strm;
            if (musicOnDisk) {
#ifdef SE_SEASONAL_MUSIC
                std::remove(seasonalMusicFile().c_str());
#endif
                useDefaultMusic();
            } else {
                menuMusicFailed = true;
            }
        } else
            Mixer::setAutoClean(musicPath, true);
    }
#endif
}

bool MenuManager::initMainMenu() {
    if (!elements) elements = std::make_unique<UI::Pool>();
    UI::Theme::load();
    UI::Theme::loadMenuFonts();
    Input::applyControls();
    initMenuMusic();
    Input::endTextInput();

#if !defined(__3DS__) && !defined(__NDS__) && !defined(VITA) && !defined(__PSP__)
    sejson::Mut config = SettingsManager::getConfigSettings();
    if (config.contains("SafeArea") && config["SafeArea"].is_number_float()) {
        builder.setSafeArea(config["SafeArea"].get<float>(), Render::getWidth(), Render::getHeight());
    }
#endif

    loadedMenus[MenuId::MainMenu] = std::make_unique<MainMenu>();
    loadedMenus[MenuId::ProjectMenu] = std::make_unique<ProjectMenu>();
    loadedMenus[MenuId::GlobalSettingsMenu] = std::make_unique<GlobalSettingsMenu>();

    // go to language menu for first time startup
    if (SettingsManager::getConfigSettings().empty()) {
        changeMenu(MenuId::LanguageMenu);
        canChangeTabs = false;
    } else {
        currentMenu = MenuId::MainMenu;
    }
    return true;
}

void MenuManager::changeMenu(MenuId id) {
    if (!elements) elements = std::make_unique<UI::Pool>();

    lastMenu = currentMenu;
    if (loadedMenus.find(id) == loadedMenus.end()) {
        switch (id) {
        case MenuId::MainMenu: {
            loadedMenus[id] = std::make_unique<MainMenu>();
            break;
        }
        case MenuId::ProjectMenu: {
            loadedMenus[id] = std::make_unique<ProjectMenu>();
            break;
        }
        case MenuId::GlobalSettingsMenu: {
            loadedMenus[id] = std::make_unique<GlobalSettingsMenu>();
            break;
        }
        case MenuId::LanguageMenu: {
            loadedMenus[id] = std::make_unique<LanguageMenu>();
            break;
        }
        case MenuId::Ingame: {
            loadedMenus[id] = std::make_unique<IngameMenu>();
            break;
        }
        case MenuId::PauseMenu: {
            loadedMenus[id] = std::make_unique<PauseMenu>();
            break;
        }
        case MenuId::LoadingMenu: {
            loadedMenus[id] = std::make_unique<LoadingMenu>();
            break;
        }
        case MenuId::NewsPostMenu: {
            loadedMenus[id] = std::make_unique<NewsPostMenu>();
            break;
        }
        case MenuId::NewsMenu: {
            loadedMenus[id] = std::make_unique<NewsMenu>();
            break;
        }
        case MenuId::SafeAreaMenu: {
            loadedMenus[id] = std::make_unique<SafeAreaMenu>();
            break;
        }
        default: {
            // TODO: error message?
            break;
        }
        }
    }
    startSlide(lastMenu, id);
    currentMenu = id;
    builder.resetFocus();
    builder.dirty = true;
}

void MenuManager::unloadMenu(MenuId id) {
    if (loadedMenus.find(id) != loadedMenus.end()) {
        loadedMenus.erase(id);
    }
}

static void buildSlideStage(UI::Builder &b) {
    const float pageHeight = b.safeHeight() - (MenuManager::canChangeTabs ? menuBarHeight : 0);
    b.element({.flags = UI::Flag::ScrollY, .w = UI::Size::grow(), .h = UI::Size::grow(), .id = stageScrollId}, [&] {
        for (const MenuId id : {slide.upper, slide.lower}) {
            b.element({.w = UI::Size::grow(), .h = UI::Size::fixed(static_cast<int>(pageHeight)), .childDirection = UI::ChildDir::UpDown}, [&] {
                MenuManager::loadedMenus[id]->build(b);
            });
        }
    });
}

static void animateSlide() {
    const float t = std::min(1.0f, static_cast<float>(nowMs() - slide.startMs) / slideMs);
    const float eased = t * t * (3.0f - 2.0f * t);
    const float position = slide.towardsLower ? eased : 1.0f - eased;
    if (UI::ScrollState *state = MenuManager::elements->findOrCreateScroll(stageScrollId)) {
        state->y = static_cast<int16_t>(std::lround(position * (state->extentH / 2)));
        MenuManager::elements->resolveScroll();
    }
    if (t >= 1.0f) {
        slide.active = false;
        MenuManager::builder.dirty = true;
    }
}

MenuId MenuManager::activeTab() {
    const auto it = loadedMenus.find(currentMenu);
    if (it == loadedMenus.end()) return currentMenu;
    const MenuId parent = it->second->parentTab();
    return parent == MenuId::None ? currentMenu : parent;
}

void MenuManager::render() {
    tickMenuMusic();
    Menu *menu = loadedMenus[currentMenu].get();

    if (builder.shouldRebuild()) {
        builder.begin(elements.get());

        if (currentMenu == MenuId::Ingame || currentMenu == MenuId::PauseMenu) {
            builder.keyboardNav = currentMenu == MenuId::PauseMenu;
            builder.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::grow(),
                                .childDirection = UI::ChildDir::UpDown,
                                .color = {0, 0, 0, 0},
                            },
                            [&] {
                                menu->build(builder);
                                if (Keyboard::isOpen())
                                    Keyboard::build(builder);
                            });
        } else {
            builder.keyboardNav = true;
            builder.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::grow(),
                                .childDirection = UI::ChildDir::UpDown,
                                .color = {68, 44, 66, 255},
                            },
                            [&] {
                                builder.element({
                                                    .w = UI::Size::grow(),
                                                    .h = UI::Size::grow(),
                                                    .childDirection = UI::ChildDir::UpDown,
                                                    .color = {118, 75, 114, 255},
                                                },
                                                [&] {
                                                    if (slide.active) buildSlideStage(builder);
                                                    else menu->build(builder);
                                                });
                                if (canChangeTabs)
                                    buildMenuBar(builder);

                                if (Keyboard::isOpen())
                                    Keyboard::build(builder);
                            });
        }

        builder.end();
        builder.layout();
    }
    menu->callback(builder);
    if (slide.active) animateSlide();

    constexpr int tabCount = 3;

    if (canChangeTabs && !builder.isEditingText()) {
        const bool tabPressed = !Keyboard::isOpen() && Input::keyHeldDuration["tab"] == 1;
        const bool shiftHeld = Input::keyHeldDuration["shift"] > 0;
        const uint8_t tab = static_cast<uint8_t>(activeTab());
        if (Input::keyHeldDuration["r"] == 1 || (tabPressed && !shiftHeld))
            changeMenu(static_cast<MenuId>((tab % tabCount) + 1));
        else if (Input::keyHeldDuration["l"] == 1 || (tabPressed && shiftHeld))
            changeMenu(static_cast<MenuId>(((tab + 1) % tabCount) + 1));
    }

    if (!slide.active) builder.input();
    UI::Painter::render(elements.get());

    static bool oldCanChangeTabs = false;
    static bool oldNavMode = false;
    if (canChangeTabs != oldCanChangeTabs || builder.isNavMode() != oldNavMode) {
        oldCanChangeTabs = canChangeTabs;
        oldNavMode = builder.isNavMode();
        builder.dirty = true;
    }
    if (toUnload != MenuId::None) {
        unloadMenu(toUnload);
        toUnload = MenuId::None;
    }
    if (projectPendingLoad) {
        loadProject();
    }
}

void MenuManager::buildMenuBar(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fixed(50),
                  .childDirection = UI::ChildDir::LeftRight,
                  .childGap = 30,
                  .padding = {50, 50, 0, 5},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
                  .color = {0, 0, 0, 0},
              },
              [&] {
                  auto tab = [&](const std::string &imagePath, MenuId menu, std::function<void()> onClickFn) -> void {
                      const bool pressed = activeTab() == menu;
                      const uint8_t flags = (pressed || b.isNavMode()) ? 0 : UI::Flag::Focusable;

                      b.element({
                                    .flags = flags,
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::grow(),
                                    .hAlign = UI::Align::Center,
                                    .vAlign = UI::Align::Center,
                                    .style = pressed ? UI::StyleId::TabPressed : UI::StyleId::Tab,
                                    .onClick = onClickFn,
                                },
                                [&] {
                                    b.image({
                                        .imagePath = imagePath,
                                        .scale = 0.5f,
                                        .hAlign = UI::Align::Center,
                                    });
                                });
                  };

                  auto tooltip = [&](const std::string &tooltip) -> void {
#if defined(__3DS__) || defined(__NDS__)
                      return;
#endif
                      if (tooltip.empty()) return;
                      b.element({
                                    .w = UI::Size::fit(),
                                    .h = UI::Size::grow(),
                                    .padding = UI::Padding::axis(15, 0),
                                    .hAlign = UI::Align::Center,
                                    .vAlign = UI::Align::Center,
                                    .style = UI::StyleId::Button,
                                },
                                [&] {
                                    b.text({
                                        .text = tooltip,
                                        .fontId = 0,
                                        .color = {255, 255, 255, 255},
                                        .hAlign = UI::Align::Center,
                                    });
                                });
                  };

                  tooltip(UI::InputHandler::Tooltip::l());

                  tab("gfx/menu/home.svg", MenuId::MainMenu, []() {
                      MenuManager::changeMenu(MenuId::MainMenu);
                  });
                  tab("gfx/menu/projects.svg", MenuId::ProjectMenu, []() {
                      MenuManager::changeMenu(MenuId::ProjectMenu);
                  });
                  tab("gfx/menu/settings.svg", MenuId::GlobalSettingsMenu, []() {
                      MenuManager::changeMenu(MenuId::GlobalSettingsMenu);
                  });

                  tooltip(UI::InputHandler::Tooltip::r());
              });
}

bool MenuManager::loadProject() {
    projectPendingLoad = false;
    cleanup();
    TextObject::cleanupText();
    deinitMenuMusic();
    Mixer::cleanupAudio();

    if (!Unzip::load()) {
        Log::logError("Could not load project: " + Unzip::filePath + ".");
        isProjectLoaded = false;
        return false;
    }
    isProjectLoaded = true;
    Unzip::cacheProjectIcon();
    return true;
}

void MenuManager::cleanup() {
    builder.cleanup();
    loadedMenus.clear();
    elements.reset();
}
