#include "menuManager.hpp"
#ifdef ENABLE_DOWNLOAD
#include "downloadMenu.hpp"
#endif
#include "ingameMenu.hpp"
#include "input.hpp"
#include "inputHandler.hpp"
#include "keyboard.hpp"
#include "languageMenu.hpp"
#include "loadingMenu.hpp"
#include "mainMenu.hpp"
#include "memoryWarning.hpp"
#include "newsMenu.hpp"
#include "overlayMenu.hpp"
#include "pauseMenu.hpp"
#include "projectMenu.hpp"
#include "projectSettings.hpp"
#include "renderer.hpp"
#include "safeAreaMenu.hpp"
#include "saveStateManagerMenu.hpp"
#include "settings.hpp"
#include "settingsMenu.hpp"
#include "theme.hpp"
#include "types.hpp"
#include <algorithm>
#include <audio.hpp>
#include <audiostack.hpp>
#include <cmath>
#include <cstdio>
#include <downloader.hpp>
#include <filesystem.hpp>
#include <log.hpp>
#include <memory>
#include <os.hpp>
#include <seasonal.hpp>
#include <timer.hpp>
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
#ifdef __PLAYDATE__
static const std::string defaultMusicPath = "gfx/menu/mm_splash.mp3";
#else
static const std::string defaultMusicPath = "gfx/menu/mm_splash.ogg";
#endif
#endif

#if defined(ENABLE_AUDIO) && defined(ENABLE_DOWNLOAD) && !defined(NO_VORBIS) && !defined(__NDS__)
#define SE_SEASONAL_MUSIC
static const std::string seasonalMusicUrl = "https://odysea.us.to/assets/audio/se_mm_seasonal.ogg";
#endif

constexpr uint32_t slideMs = 350;
constexpr uint16_t stageScrollId = 0xF001;
constexpr float menuBarHeight = 50;

static struct {
    enum class Kind : uint8_t { Vertical,
                                Horizontal,
                                Sheet };
    bool active = false;
    bool started = false;
    Kind kind = Kind::Vertical;
    MenuId first = MenuId::None;
    MenuId second = MenuId::None;
    bool forwards = false;
    Timer timer{false};
} slide;

bool MenuManager::backPressed() {
    return Input::keyHeldDuration["b"] == 1 || Input::keyHeldDuration["escape"] == 1;
}

static Menu *loaded(MenuId id) {
    const auto it = MenuManager::loadedMenus.find(id);
    return it == MenuManager::loadedMenus.end() ? nullptr : it->second.get();
}

static MenuId rootOf(MenuId id) {
    for (int depth = 0; depth < 8; depth++) {
        const Menu *menu = loaded(id);
        if (!menu) return depth == 0 ? MenuId::None : id;
        const MenuId parent = menu->parent();
        if (parent == MenuId::None) return id;
        id = parent;
    }
    return id;
}

static const std::vector<MenuId> &tabOrder() {
    static const std::vector<MenuId> order = {
        MenuId::MainMenu,
        MenuId::ProjectMenu,
#ifdef ENABLE_DOWNLOAD
        MenuId::DownloadMenu,
#endif
        MenuId::GlobalSettingsMenu,
    };
    return order;
}

static int tabIndex(MenuId id) {
    const auto &order = tabOrder();
    const auto it = std::find(order.begin(), order.end(), id);
    return it == order.end() ? -1 : static_cast<int>(it - order.begin());
}

static bool isTab(MenuId id) {
    return tabIndex(id) >= 0;
}

static MenuId lastPageOfTab[8] = {};

static void startSlide(MenuId from, MenuId to) {
    slide.active = false;
    const Menu *fromMenu = loaded(from), *toMenu = loaded(to);
    if (!fromMenu || !toMenu) return;

    MenuId child = MenuId::None, base = MenuId::None;
    bool opening = false;
    Presentation presentation = Presentation::None;
    if (fromMenu->parent() == to) {
        child = from, base = to, presentation = fromMenu->presentation();
    } else if (toMenu->parent() == from) {
        child = to, base = from, opening = true, presentation = toMenu->presentation();
    }

    if (presentation == Presentation::Sheet) {
        slide.kind = decltype(slide.kind)::Sheet;
        slide.first = base;
        slide.second = child;
        slide.forwards = opening;
    } else if (presentation == Presentation::Push) {
        slide.kind = decltype(slide.kind)::Vertical;
        slide.first = base;
        slide.second = child;
        slide.forwards = opening;
    } else if (child == MenuId::None && MenuManager::canChangeTabs) {
        const MenuId fromTab = rootOf(from), toTab = rootOf(to);
        if (!isTab(fromTab) || !isTab(toTab) || fromTab == toTab) return;
        slide.kind = decltype(slide.kind)::Horizontal;
        slide.forwards = tabIndex(fromTab) < tabIndex(toTab);
        slide.first = slide.forwards ? from : to;
        slide.second = slide.forwards ? to : from;
    } else return;

    slide.active = true;
    slide.started = false;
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

#if defined(SE_SEASONAL_MUSIC) && defined(ENABLE_MENU)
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
    if (Mixer::audioEnabled && !(settings.contains("MenuMusic") && settings["MenuMusic"].is_boolean() && !settings["MenuMusic"].get<bool>())) {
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

#ifdef ENABLE_MENU

#if !defined(__3DS__) && !defined(__NDS__) && !defined(VITA) && !defined(__PSP__)
    sejson::Mut config = SettingsManager::getConfigSettings();
    if (config.contains("SafeArea") && config["SafeArea"].is_number_float()) {
        builder.setSafeArea(config["SafeArea"].get<float>(), Render::getWidth(), Render::getHeight());
    }
#endif

    loadedMenus[MenuId::MainMenu] = std::make_unique<MainMenu>();
    loadedMenus[MenuId::ProjectMenu] = std::make_unique<ProjectMenu>();
#ifdef ENABLE_DOWNLOAD
    loadedMenus[MenuId::DownloadMenu] = std::make_unique<DownloadMenu>();
#endif
    loadedMenus[MenuId::GlobalSettingsMenu] = std::make_unique<GlobalSettingsMenu>();

    if (const auto prepared = MemoryWarning::prepare(); !prepared.has_value()) {
        Log::logWarning("Memory warning unavailable: " + prepared.error());
    }

    // go to language menu for first time startup
    if (SettingsManager::getConfigSettings().empty()) {
        changeMenu(MenuId::LanguageMenu);
        canChangeTabs = false;
    } else {
        currentMenu = MenuId::MainMenu;
    }

    Render::getGlobalRenderer()->window->setVsync(true);
#endif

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
#ifdef ENABLE_DOWNLOAD
        case MenuId::DownloadMenu: {
            loadedMenus[id] = std::make_unique<DownloadMenu>();
            break;
        }
#endif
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
        case MenuId::SaveStateManagerMenu: {
            loadedMenus[id] = std::make_unique<SaveStateManagerMenu>();
            break;
        }
        case MenuId::OverlayMenu: {
            loadedMenus[id] = std::make_unique<OverlayMenu>();
            break;
        }
        default: {
            Log::logError("Unknown menu id: " + std::to_string(static_cast<int>(id)));
            return;
        }
        }
    }
    startSlide(lastMenu, id);
    currentMenu = id;
    builder.resetFocus();
    builder.dirty = true;
}

void MenuManager::switchTab(MenuId tab) {
    if (!isTab(tab)) return;
    const MenuId fromTab = activeTab();
    if (fromTab == tab) {
        lastPageOfTab[tabIndex(tab)] = MenuId::None;
        if (currentMenu != tab) changeMenu(tab);
        return;
    }

    if (isTab(fromTab)) lastPageOfTab[tabIndex(fromTab)] = currentMenu;

    MenuId target = tab;
    const MenuId remembered = lastPageOfTab[tabIndex(tab)];
    if (remembered != MenuId::None && loaded(remembered) && rootOf(remembered) == tab) target = remembered;
    changeMenu(target);
}

void MenuManager::unloadMenu(MenuId id) {
    if (loadedMenus.find(id) != loadedMenus.end()) {
        loadedMenus.erase(id);
    }
}

static void buildSlidePage(UI::Builder &b, MenuId id, UI::Size width, int height, const UI::Color &color = {0, 0, 0, 0}) {
    b.element({.w = width, .h = UI::Size::fixed(height), .childDirection = UI::ChildDir::UpDown, .color = color}, [&] {
        if (Menu *menu = loaded(id)) menu->build(b);
    });
}

static void buildSlideStage(UI::Builder &b) {
    const int pageHeight = static_cast<int>(b.safeHeight() - (MenuManager::canChangeTabs ? menuBarHeight : 0));
    const int pageWidth = static_cast<int>(b.safeWidth());

    if (slide.kind == decltype(slide.kind)::Sheet) {
        const UI::Rect &safe = MenuManager::elements->safeArea;
        b.element({.w = UI::Size::grow(), .h = UI::Size::grow(), .childDirection = UI::ChildDir::UpDown}, [&] {
            buildSlidePage(b, slide.first, UI::Size::grow(), pageHeight);
            b.element({.flags = UI::Flag::Floating | UI::Flag::ScrollY,
                       .w = UI::Size::fixed(pageWidth),
                       .h = UI::Size::fixed(pageHeight),
                       .x = static_cast<int16_t>(std::lround(safe.x / b.scale)),
                       .y = static_cast<int16_t>(std::lround(safe.y / b.scale)),
                       .id = stageScrollId},
                      [&] {
                          buildSlidePage(b, slide.second, UI::Size::fixed(pageWidth), pageHeight, UI::Theme::palette.page);
                      });
        });
        return;
    }

    const bool horizontal = slide.kind == decltype(slide.kind)::Horizontal;
    const UI::Size width = horizontal ? UI::Size::fixed(pageWidth) : UI::Size::grow();
    b.element({.flags = UI::Flag::ScrollY,
               .w = UI::Size::grow(),
               .h = UI::Size::grow(),
               .childDirection = horizontal ? UI::ChildDir::LeftRight : UI::ChildDir::UpDown,
               .id = stageScrollId},
              [&] {
                  buildSlidePage(b, slide.first, width, pageHeight);
                  buildSlidePage(b, slide.second, width, pageHeight);
              });
}

static float stagePageWidth() {
    const UI::Pool &pool = *MenuManager::elements;
    for (uint16_t i = 0; i < pool.count; i++) {
        const UI::Element &e = pool.elements[i];
        if ((e.flags & UI::Flag::ScrollY) && e.id == stageScrollId && e.firstChild != UI::NONE) return pool.elements[e.firstChild].rect.w;
    }
    return pool.safeArea.w;
}

static void animateSlide() {
    if (!slide.started) {
        slide.started = true;
        slide.timer.start();
    }
    const float t = std::min(1.0f, static_cast<float>(slide.timer.getTimeMs()) / slideMs);
    const float eased = t * t * (3.0f - 2.0f * t);
    const float progress = slide.forwards ? eased : 1.0f - eased;
    if (UI::ScrollState *state = MenuManager::elements->findOrCreateScroll(stageScrollId)) {
        switch (slide.kind) {
        case decltype(slide.kind)::Horizontal:
            state->x = static_cast<int16_t>(std::lround(progress * stagePageWidth()));
            state->y = 0;
            break;
        case decltype(slide.kind)::Vertical:
            state->x = 0;
            state->y = static_cast<int16_t>(std::lround(progress * (state->extentH / 2.0f)));
            break;
        case decltype(slide.kind)::Sheet:
            state->x = 0;
            state->y = static_cast<int16_t>(-std::lround((1.0f - progress) * state->extentH));
            break;
        }
        MenuManager::elements->resolveScroll();
    }
    if (t >= 1.0f) {
        slide.active = false;
        MenuManager::builder.dirty = true;
    }
}

MenuId MenuManager::activeTab() {
    const MenuId root = rootOf(currentMenu);
    return root == MenuId::None ? currentMenu : root;
}

#ifdef __PLAYDATE__
static void stepProjectLoad();
#endif

void MenuManager::render() {
    tickMenuMusic();
    Menu *menu = loaded(currentMenu);
    if (!menu) return;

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
                                .color = UI::Theme::palette.background,
                            },
                            [&] {
                                builder.element({
                                                    .w = UI::Size::grow(),
                                                    .h = UI::Size::grow(),
                                                    .childDirection = UI::ChildDir::UpDown,
                                                    .color = UI::Theme::palette.page,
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

    if (canChangeTabs && !builder.isEditingText()) {
        const bool tabPressed = !Keyboard::isOpen() && Input::keyHeldDuration["tab"] == 1;
        const bool shiftHeld = Input::keyHeldDuration["shift"] > 0;
        const int tab = tabIndex(activeTab());
        const int tabCount = static_cast<int>(tabOrder().size());
        if (tab >= 0 && (Input::keyHeldDuration["r"] == 1 || (tabPressed && !shiftHeld)))
            switchTab(tabOrder()[(tab + 1) % tabCount]);
        else if (tab >= 0 && (Input::keyHeldDuration["l"] == 1 || (tabPressed && shiftHeld)))
            switchTab(tabOrder()[(tab + tabCount - 1) % tabCount]);
    }

    if (!slide.active) builder.input();
    UI::Painter::render(elements.get());
    Render::renderVirtualCursor();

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
#ifdef __PLAYDATE__
    stepProjectLoad();
#endif
#ifdef WII
    if ((currentMenu != MenuId::Ingame && currentMenu != MenuId::PauseMenu) &&
        (Input::getControllerType() == ControllerType::Wiimote || Input::getControllerType() == ControllerType::WiimoteNunchuk) &&
        Input::keyHeldDuration["l"] > 0) OS::toExit = true;
#endif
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
                                        .mono = true,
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
                                        .color = UI::Theme::palette.text,
                                        .hAlign = UI::Align::Center,
                                    });
                                });
                  };

                  tooltip(UI::InputHandler::Tooltip::l());

                  tab("gfx/menu/home.svg", MenuId::MainMenu, []() {
                      MenuManager::switchTab(MenuId::MainMenu);
                  });
                  tab("gfx/menu/projects.svg", MenuId::ProjectMenu, []() {
                      MenuManager::switchTab(MenuId::ProjectMenu);
                  });
#ifdef ENABLE_DOWNLOAD
                  tab("gfx/menu/download.svg", MenuId::DownloadMenu, []() {
                      MenuManager::switchTab(MenuId::DownloadMenu);
                  });
#endif
                  tab("gfx/menu/settings.svg", MenuId::GlobalSettingsMenu, []() {
                      MenuManager::switchTab(MenuId::GlobalSettingsMenu);
                  });

                  tooltip(UI::InputHandler::Tooltip::r());
              });
}

#ifdef __PLAYDATE__
static bool projectLoading = false;
static int loadingFramesShown = 0;

static void stepProjectLoad() {
    if (!projectLoading) return;
    if (loadingFramesShown++ < 2) return;

    switch (Unzip::stepStagedLoad()) {
    case Unzip::LoadStep::Working:
        return;
    case Unzip::LoadStep::Failed:
        projectLoading = false;
        Log::logError("Could not load project: " + Unzip::filePath + ".");
        MenuManager::isProjectLoaded = false;
        MenuManager::cleanup();
        MenuManager::initMainMenu();
        return;
    case Unzip::LoadStep::Done:
        projectLoading = false;
        MenuManager::isProjectLoaded = true;
        Unzip::cacheProjectIcon();
        return;
    }
}
#endif

bool MenuManager::loadProject() {
    projectPendingLoad = false;
    cleanup();
    TextObject::cleanupText();
    deinitMenuMusic();
    Mixer::cleanupAudio();

#ifdef __PLAYDATE__
    Unzip::beginStagedLoad();
    projectLoading = true;
    loadingFramesShown = 0;
    changeMenu(MenuId::LoadingMenu);
    return true;
#else
    if (!Unzip::load()) {
        Log::logError("Could not load project: " + Unzip::filePath + ".");
        isProjectLoaded = false;
        initMainMenu(); // TODO: maybe we should add a error handler screen in the future...
        return false;
    }
    isProjectLoaded = true;
    Unzip::cacheProjectIcon();
    return true;
#endif
}

void MenuManager::cleanup() {
    builder.cleanup();
    loadedMenus.clear();
    elements.reset();
}
