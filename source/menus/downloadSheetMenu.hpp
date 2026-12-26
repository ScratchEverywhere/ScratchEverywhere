#pragma once
#include "menuManager.hpp"
#include <project_source.hpp>
#include <thread.hpp>
#include <timer.hpp>

class SE_EXPORT DownloadSheetMenu : public Menu {
  public:
    explicit DownloadSheetMenu(const RemoteProject &project, bool autoStart = false);
    ~DownloadSheetMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::DownloadMenu; }
    Presentation presentation() const override { return Presentation::Sheet; }

  private:
    enum class Phase : uint8_t { Ready,
                                 Downloading,
                                 Done,
                                 Failed };

    RemoteProject project;
    Phase phase = Phase::Ready;
    bool playAfter = false;
    bool alreadyInstalled = false;
    bool outdated = false;
    std::string thumbPath;
    std::string installedPath;

    InstallProgress progress;
    InstallResult result;
    SE_Thread thread;
    SE_Mutex mutex;
    bool workerDone = false;
    Timer pulse{false};

    static void workerMain(void *self);
    void start(bool play);
    void finish();
};
