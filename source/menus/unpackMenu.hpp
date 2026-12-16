#pragma once
#include "menuManager.hpp"
#include <string>
#include <thread.hpp>

struct UnpackTask {
    std::string sb3Path;
    std::string unpackedPath;
    SE_Mutex mtx;
    bool done = false;
    bool success = false;
    bool alreadyUnpacked = false;
    size_t doneFiles = 0;
    size_t totalFiles = 0;
    bool cancel = false;
    bool aborted = false;
#ifdef __PLAYDATE__
    bool started = false;
    size_t nextFile = 0;
#endif
};

class SE_EXPORT UnpackMenu : public Menu {
  private:
    std::string projectPath;
    std::string unpackedPath;
    UnpackTask task;
    SE_Thread thread;
    bool threadStarted = false;
#ifdef __PLAYDATE__
    int framesShown = 0;
    void step();
#endif

  public:
    UnpackMenu(const std::string &projectPath);
    ~UnpackMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    MenuId parent() const override { return MenuId::ProjectMenu; }
    void requestCancel();
};
