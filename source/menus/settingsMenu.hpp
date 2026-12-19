#pragma once
#include "audio.hpp"
#include "menuManager.hpp"
#include "renderer.hpp"
#include <se_json.hpp>
#include <thread.hpp>

class SE_EXPORT SettingsMenu : public Menu {
  public:
    sejson::Mut json;

    SettingsMenu() = default;
    virtual ~SettingsMenu() override {};
    void section(UI::Builder &b, const std::string &name);
    void toggle(UI::Builder &b, const std::string &jsonKey, const std::string &name, bool defaultValue = false, std::function<void(bool)> onChange = nullptr);
    void flagToggle(UI::Builder &b, const std::string &id, const std::string &name, bool value, std::function<void(bool)> onChange);
    bool isToggled(const std::string &jsonKey);
    bool isToggled(const std::string &jsonKey, bool defaultValue);
    void button(UI::Builder &b, const std::string &name, std::function<void()> onClick = nullptr, bool fullWidth = false);
    void dropdown(UI::Builder &b, const std::string &jsonKey, const std::string &name, const std::vector<std::string> &options, const std::string &fallback, const std::string &translationPrefix = "");
    virtual void build(UI::Builder &b) override {};
};

class SE_EXPORT GlobalSettingsMenu : public SettingsMenu {
  private:
    std::vector<std::string> rendererList;
    std::vector<std::string> windowingList;
    std::vector<std::string> audioEngineList;
    sejson::Mut loadedJson;

    static void cacheScanThread(void *self);
    void startCacheScan();
    void stopCacheScan();

    std::string cacheSize = "...";
    bool cacheRequested = false;
    bool threadStarted = false;
    SE_Thread thread;
    SE_Mutex mutex;
    unsigned int cacheState = 0; // 0 idle, 1 running, 2 finished
    bool cacheCancel = false;
    long cacheBytes = 0;

    void changeProjectPath();
    void applyProjectPath(const std::string &path);

  public:
    GlobalSettingsMenu();
    ~GlobalSettingsMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
};
