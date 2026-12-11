#pragma once
#include "menuManager.hpp"
#include <thread.hpp>
#include <ui/textEdit.hpp>
#include <unordered_map>

class SE_EXPORT ProjectMenu : public Menu {
  private:
    std::vector<std::string> projectFiles;
    std::vector<std::string> folders;
    std::vector<std::string> shown;
    std::unordered_map<std::string, std::string> iconOf;
    std::string currentFolder;
    bool showingSearch = false;
    bool everLoaded = false;
    bool awaitingList = false;
    std::string targetFolder;
    std::string searchText;
    UI::TextEdit searchEdit;
    uint8_t page = 0;
    uint8_t maxPages = 1;
    static constexpr int projectsPerPage = 90;

    enum class Sort { NameAZ,
                      NameZA,
                      RecentlyPlayed,
                      OldestPlayed,
                      RecentlyModified,
                      OldestModified,
                      Largest,
                      Smallest,
                      Count };
    static Sort sortMode;
    static bool sortLoaded;

    struct Request {
        uint32_t id = 0;
        std::string root, folder, query;
        Sort sort = Sort::NameAZ;
        std::unordered_map<std::string, long> played;
        bool rescan = false, fullRefresh = false, resetPage = true, wantIcons = false;
    };

    struct Snapshot {
        uint32_t requestId = 0;
        bool iconsOnly = false, searching = false, resetPage = true;
        std::string folder;
        std::vector<std::string> projectFiles, folders, shown;
        std::unordered_map<std::string, std::string> icons;
    };

    Request activeRequest;
    Request queued;
    bool hasQueued = false;
    uint32_t lastRequestId = 0;

    SE_Thread thread;
    SE_Mutex mutex;
    bool workerStarted = false;
    bool workerDone = false;
    bool cancelFlag = false;
    bool hasResult = false;
    Snapshot result;
    static bool threadsUnavailable;
    uint8_t syncWait = 0;

    struct Meta {
        std::vector<uint32_t> folded;
        std::string lowered;
        long size = -1, modified = -1;
        std::string icon;
        bool iconResolved = false;
    };
    std::unordered_map<std::string, Meta> wMeta;
    std::vector<std::string> wFiles, wDirs, wIndex;
    std::string wScanFolder;
    bool wScanValid = false, wIndexBuilt = false;

    static void workerMain(void *self);
    void runJob();
    bool cancelled();
    void publish(Snapshot &&s);
    Meta &metaFor(const std::string &path);
    bool scanTree(const std::string &root, const std::string &folder, int depth, std::vector<std::string> &out);
    bool sortPaths(const Request &req, std::vector<std::string> &list);

    void request(bool rescan, bool fullRefresh, bool resetPage);
    void pump();
    bool drain();
    void adopt(Snapshot &&s);
    void navigate(const std::string &folder);
    const std::string &iconFor(const std::string &path) const;

    bool isSearching() const;
    void cycleSort();
    void deleteCurrentGroup();
    void goUp();
    int entryCount() const;

  public:
    ProjectMenu();
    ~ProjectMenu() override;
    void refresh();
    void build(UI::Builder &b) override;
    void callback(UI::Builder &b) override;
    void buildProjects(UI::Builder &b);
    void noProjects(UI::Builder &b);
};