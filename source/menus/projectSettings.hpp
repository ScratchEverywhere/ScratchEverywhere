#pragma once
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <se_json.hpp>
#include <translation.hpp>
#ifdef ENABLE_DOWNLOAD
#include <install_index.hpp>
#include <optional>
#include <project_source.hpp>
#include <thread.hpp>
#endif

class SE_EXPORT ProjectSettingsMenu : public SettingsMenu {
  private:
    std::string projectPath;
    std::string fileSize;
    std::string loadedSettings;
    bool hasUnpackedCopy = false;
    bool hasCachedIcon = false;
    bool editingDefaults = false;
    bool confirmingDelete = false;
    bool deleteFailed = false;
    bool deleted = false;
    sejson::Mut userDefaults;

#ifdef ENABLE_DOWNLOAD
    std::optional<InstalledEntry> origin;
    std::optional<RemoteProject> originLatest;
    SE_Thread originThread;
    SE_Mutex originMutex;
    bool originLoaded = false;
    bool originStarted = false;
    bool originDone = false;
    bool originClosing = false;

    static void originMain(void *self);
    void runOriginCheck();
    void loadOrigin();
    bool updateAvailable() const;
    void openUpdate();
#endif

    void saveDefaults();
    void deleteProject();
    void goBack();
    void launch(bool unpackDefault);
    bool unpackByDefault() const;
    bool fallbackBool(const std::string &key, bool builtIn);
    std::string fallbackString(const std::string &key, const std::string &builtIn);

  public:
    ProjectSettingsMenu(const std::string &projectPath);
    ProjectSettingsMenu();
    static void play(const std::string &projectPath);
    ~ProjectSettingsMenu() override;
    void info(UI::Builder &b, const std::string &text);
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return editingDefaults ? MenuId::GlobalSettingsMenu : MenuId::ProjectMenu; }
    Presentation presentation() const override { return Presentation::Sheet; }
};
