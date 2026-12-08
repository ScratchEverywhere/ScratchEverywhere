#pragma once
#include "menuManager.hpp"

class SE_EXPORT ProjectMenu : public Menu {
  private:
    std::vector<std::string> projectFiles;
    std::vector<std::string> folders;
    std::string currentFolder;
    uint8_t page = 0;
    uint8_t maxPages = 1;
    static constexpr int projectsPerPage = 90;

    enum class Sort { NameAZ, NameZA, RecentlyPlayed, OldestPlayed, RecentlyModified, OldestModified, Largest, Smallest, Count };
    static Sort sortMode;
    static bool sortLoaded;

    void sortProjects();
    void cycleSort();
    void deleteCurrentGroup();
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
