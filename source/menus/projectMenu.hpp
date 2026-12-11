#pragma once
#include "menuManager.hpp"
#include <ui/textEdit.hpp>

class SE_EXPORT ProjectMenu : public Menu {
  private:
    std::vector<std::string> projectFiles;
    std::vector<std::string> folders;
    std::vector<std::string> shown;
    std::string currentFolder;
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

    struct Meta {
        std::vector<uint32_t> folded;
        std::string lowered;
        long size = -1, modified = -1;
        std::string icon;
        bool iconResolved = false;
    };
    std::unordered_map<std::string, Meta> meta;
    Meta &metaFor(const std::string &path);
    const std::string &iconFor(const std::string &path);

    bool isSearching() const;
    void collectMatches(const std::string &folder, std::vector<std::string> &out, int depth) const;
    void sortProjects();
    void cycleSort();
    void deleteCurrentGroup();
    void goUp();
    void loadFolder(const std::string &folder);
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
