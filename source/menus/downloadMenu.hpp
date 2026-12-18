#pragma once
#include "menuManager.hpp"
#include <install_index.hpp>
#include <project_source.hpp>
#include <set>
#include <thread.hpp>
#include <timer.hpp>
#include <ui/textEdit.hpp>
#include <unordered_map>

class SE_EXPORT DownloadMenu : public Menu {
  public:
    DownloadMenu();
    ~DownloadMenu() override;
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    void refreshInstalled();

  private:
    enum class State : uint8_t { Loading,
                                 Ready,
                                 Failed };

    State state = State::Loading;
    std::vector<RemoteProject> items;
    bool hasMore = false;
    std::set<std::string> thumbsReady;
    std::unordered_map<std::string, InstalledEntry> installed;
    std::vector<std::string> shownThumbPaths;

    RemoteListRequest request;
    std::unordered_map<std::string, std::string> sortBySource;
    std::string searchText;
    UI::TextEdit searchEdit;
    Timer searchTimer{false};
    bool searchPending = false;
    bool hasQueued = true;

    SE_Thread thread;
    SE_Mutex mutex;
    bool cancelFlag = false;
    uint32_t jobSerial = 0;
    uint32_t workerJob = 0;
    RemoteListRequest workerRequest;
    bool workerDone = true;
    bool outListed = false;
    bool outChanged = false;
    uint32_t outJob = 0;
    RemoteListResult outList;
    std::set<std::string> outThumbs;

    static void workerMain(void *self);
    void run();
    bool isCancelled();
    void setCancelled(bool value);
    void startJob();
    void queue();
    void evictThumbs();
    void openProject(const RemoteProject &project);
    void selectSource(const std::string &id);
    std::string sortLabel(ProjectSource &source) const;
};
