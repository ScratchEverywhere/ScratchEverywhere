#pragma once
#include <se_export.hpp>
#include <ui/ui.hpp>

enum class MenuId : uint8_t {
    None,
    // DONT MOVE THESE THREE PLEASE
    MainMenu,
    ProjectMenu,
    GlobalSettingsMenu,

    ProjectSettingsMenu,
    UnpackMenu,
    ControlsMenu,
    LanguageMenu,
    LoadingMenu,
    Ingame,
    PauseMenu,
    PopupMenu,
    TextInputMenu,
    SafeAreaMenu,
    GroupPickerMenu,
    NewsMenu,
    NewsPostMenu,
};

class SE_EXPORT Menu {
  public:
    // only gets called when UI needs to rebuild.
    virtual void build(UI::Builder &b) = 0;
    // gets called every frame. shouldn't be used to build UI unless you really have to.
    virtual void callback(UI::Builder &b) {};
    // menus with a non-negative index slide vertically, in index order, when switching between each other. (this is primarily for the main and news menus)
    virtual int slideIndex() const { return -1; }
    // the tab this menu is shown under when it isn't a tab itself.
    virtual MenuId parentTab() const { return MenuId::None; }
    Menu() = default;
    virtual ~Menu() = default;
};

namespace MenuManager {
extern std::unique_ptr<UI::Pool> elements;
extern MenuId currentMenu;
extern MenuId lastMenu;
extern MenuId toUnload;
extern std::unordered_map<MenuId, std::unique_ptr<Menu>> loadedMenus;
extern UI::Builder builder;
extern bool isProjectLoaded;
extern bool projectPendingLoad;
extern bool canChangeTabs;
extern bool menuMusicFailed;
MenuId activeTab();
bool initMainMenu();
void render();
void buildMenuBar(UI::Builder &b);
void changeMenu(MenuId id);
void unloadMenu(MenuId id);
bool loadProject();
void initMenuMusic();
void deinitMenuMusic();
void tickMenuMusic();
void cleanup();
}; // namespace MenuManager
