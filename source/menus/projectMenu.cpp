#include "projectMenu.hpp"
#include "filesystem.hpp"
#include "image.hpp"
#include "input.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "projectSettings.hpp"
#include "theme.hpp"
#include "types.hpp"
#include <algorithm>
#include <cctype>
#include <log.hpp>
#include <memory>
#include <settings.hpp>
#include <translation.hpp>
#include <unordered_map>
#include <unzip.hpp>

ProjectMenu::Sort ProjectMenu::sortMode = ProjectMenu::Sort::NameAZ;
bool ProjectMenu::sortLoaded = false;

static const char *const sortIds[] = {"az", "za", "played", "oldplayed", "modified", "oldmodified", "largest", "smallest"};
static const char *const sortKeys[] = {"ui.sort.az", "ui.sort.za", "ui.sort.recentlyPlayed", "ui.sort.oldestPlayed", "ui.sort.recentlyModified", "ui.sort.oldestModified", "ui.sort.largest", "ui.sort.smallest"};

#if defined(ENABLE_SVG) && !defined(__NDS__)
static const std::string defaultIcon = "gfx/menu/default-icon.svg";
#else
static const std::string defaultIcon;
#endif

static std::string baseName(const std::string &path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

void ProjectMenu::sortProjects() {
    const auto lower = [](const std::string &a, const std::string &b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return std::tolower(x) < std::tolower(y); });
    };

    struct Entry {
        std::string path;
        long key = 0;
        bool hasKey = true;
    };
    std::vector<Entry> entries;
    entries.reserve(shown.size());

    const bool byPlayed = sortMode == Sort::RecentlyPlayed || sortMode == Sort::OldestPlayed;
    const auto played = byPlayed ? SettingsManager::getPlayedTimes() : std::unordered_map<std::string, long>{};
    for (auto &path : shown) {
        Entry e{path};
        switch (sortMode) {
        case Sort::RecentlyPlayed:
        case Sort::OldestPlayed: {
            auto it = played.find(path);
            e.hasKey = it != played.end();
            if (e.hasKey) e.key = it->second;
            break;
        }
        case Sort::RecentlyModified:
        case Sort::OldestModified:
            e.key = FileSystem::fileModifiedTime(OS::getScratchFolderLocation() + path);
            break;
        case Sort::Largest:
        case Sort::Smallest:
            e.key = FileSystem::getFileSize(OS::getScratchFolderLocation() + path);
            break;
        default:
            break;
        }
        entries.push_back(std::move(e));
    }

    const bool descending = sortMode == Sort::RecentlyPlayed || sortMode == Sort::RecentlyModified || sortMode == Sort::Largest;
    std::stable_sort(entries.begin(), entries.end(), [&](const Entry &a, const Entry &b) {
        const std::string nameA = baseName(a.path), nameB = baseName(b.path);
        if (sortMode == Sort::NameAZ) return lower(nameA, nameB);
        if (sortMode == Sort::NameZA) return lower(nameB, nameA);
        if (a.hasKey != b.hasKey) return a.hasKey;
        if (a.key != b.key) return descending ? a.key > b.key : a.key < b.key;
        return lower(nameA, nameB);
    });

    for (size_t i = 0; i < entries.size(); i++)
        shown[i] = std::move(entries[i].path);

    icons.clear();
    for (const auto &path : shown) {
#ifdef __NDS__
        icons.emplace_back();
#else
        icons.push_back(Unzip::findProjectIcon(path));
#endif
    }
}

void ProjectMenu::cycleSort() {
    sortMode = static_cast<Sort>((static_cast<int>(sortMode) + 1) % static_cast<int>(Sort::Count));
    SettingsManager::setProjectSort(sortIds[static_cast<int>(sortMode)]);
    page = 0;
    sortProjects();
}

ProjectMenu::ProjectMenu() {
    if (!sortLoaded) {
        sortLoaded = true;
        const std::string saved = SettingsManager::getProjectSort();
        for (int i = 0; i < static_cast<int>(Sort::Count); i++)
            if (saved == sortIds[i]) sortMode = static_cast<Sort>(i);
    }
    Unzip::migrateLegacyUnpacked();
    loadFolder("");
}

bool ProjectMenu::isSearching() const {
    return searchText.find_first_not_of(" \t") != std::string::npos;
}

int ProjectMenu::entryCount() const {
    if (isSearching()) return shown.size();
    return (currentFolder.empty() ? 0 : 1) + folders.size() + shown.size();
}

void ProjectMenu::collectMatches(const std::string &folder, std::vector<std::string> &out, int depth) const {
    const auto lowerCase = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
        return text;
    };
    const size_t first = searchText.find_first_not_of(" \t"), last = searchText.find_last_not_of(" \t");
    const std::string query = lowerCase(searchText.substr(first, last - first + 1));

    for (const auto &file : Unzip::getProjectFiles(OS::getScratchFolderLocation() + folder))
        if (lowerCase(file.substr(0, file.size() - 4)).find(query) != std::string::npos) out.push_back(folder + file);

    if (depth <= 0) return;
    for (const auto &group : Unzip::getProjectFolders(OS::getScratchFolderLocation() + folder))
        collectMatches(folder + group + "/", out, depth - 1);
}

void ProjectMenu::loadFolder(const std::string &folder) {
    currentFolder = folder;
    projectFiles = Unzip::getProjectFiles(OS::getScratchFolderLocation() + folder);
    folders = Unzip::getProjectFolders(OS::getScratchFolderLocation() + folder);

    shown.clear();
    if (isSearching()) {
        collectMatches("", shown, 4);
    } else {
        for (const auto &file : projectFiles)
            shown.push_back(folder + file);
    }
    sortProjects();

    page = 0;
    maxPages = std::max(1, (entryCount() + projectsPerPage - 1) / projectsPerPage);
}

void ProjectMenu::refresh() {
    const uint8_t oldPage = page;
    if (!currentFolder.empty() && !FileSystem::isDirectory(OS::getScratchFolderLocation() + currentFolder)) currentFolder.clear();
    loadFolder(currentFolder);
    page = std::min<int>(oldPage, maxPages - 1);
    MenuManager::builder.dirty = true;
}

void ProjectMenu::deleteCurrentGroup() {
    if (currentFolder.empty() || !folders.empty() || !projectFiles.empty()) return;
    auto leftovers = FileSystem::listDirectory(OS::getScratchFolderLocation() + currentFolder);
    if (!leftovers.has_value() || !leftovers.value().empty()) return;
    FileSystem::removeDirectory(OS::getScratchFolderLocation() + currentFolder);
    std::string parent = currentFolder.substr(0, currentFolder.size() - 1);
    const size_t slash = parent.find_last_of('/');
    loadFolder(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
}

void ProjectMenu::callback(UI::Builder &b) {
    if (!currentFolder.empty() && !b.isEditingText() && Input::keyHeldDuration["b"] == 1) {
        std::string parent = currentFolder.substr(0, currentFolder.size() - 1);
        const size_t slash = parent.find_last_of('/');
        loadFolder(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
        b.dirty = true;
    }
}

ProjectMenu::~ProjectMenu() {
}

void ProjectMenu::buildProjects(UI::Builder &b) {
    const bool searching = isSearching();
    std::string title = std::to_string(shown.size()) + " " + TranslationManager::getTranslation("ui.menu.projects");
    if (!currentFolder.empty() && !searching) title = currentFolder.substr(0, currentFolder.size() - 1) + " - " + title;
    b.text({.text = title, .scale = 1.15, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});

    const auto actionButton = [&](const std::string &label, std::function<void()> onClick) {
        b.element({.flags = UI::Flag::Focusable,
                   .w = UI::Size::fit(),
                   .h = UI::Size::fit(),
                   .padding = UI::Padding::axis(6, 14),
                   .hAlign = UI::Align::Center,
                   .vAlign = UI::Align::Center,
                   .style = UI::StyleId::Button,
                   .onClick = [&b, onClick] {
                       onClick();
                       b.dirty = true;
                   }},
                  [&] {
                      b.text({.text = TranslationManager::getTranslation(label), .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                  });
    };

    const bool groupIsEmpty = !searching && !currentFolder.empty() && entryCount() == 1;
    if (groupIsEmpty)
        b.text({.text = TranslationManager::getTranslation("ui.groups.empty"), .fontId = 1, .scale = 0.85, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
    else if (searching && shown.empty())
        b.text({.text = TranslationManager::getTranslation("ui.search.noResults"), .fontId = 1, .scale = 0.85, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});

    b.element({.w = UI::Size::grow(),
               .h = UI::Size::fit(),
               .childDirection = UI::ChildDir::LeftRight,
               .childGap = 10,
               .hAlign = UI::Align::Center,
               .vAlign = UI::Align::Center},
              [&] {
                  if (shown.size() > 1 || searching)
                      actionButton(TranslationManager::getTranslation("ui.sort.label") + ": " + TranslationManager::getTranslation(sortKeys[static_cast<int>(sortMode)]), [this] { cycleSort(); });

                  b.textField({
                      .value = &searchText,
                      .edit = &searchEdit,
                      .id = 2,
                      .placeholder = TranslationManager::getTranslation("ui.search.placeholder"),
                      .maxW = 350,
                      .onChange = [this] { loadFolder(currentFolder); },
                  });

                  if (currentFolder.empty()) {
                      actionButton("ui.groups.new", [this] {
                          const std::string name = Unzip::sanitizeGroupName(Input::openSoftwareKeyboard(TranslationManager::getTranslation("ui.groups.enterName").c_str()));
                          if (name.empty()) return;
                          FileSystem::createDirectory(OS::getScratchFolderLocation() + name + "/");
                          loadFolder("");
                      });
                  } else if (groupIsEmpty) {
                      actionButton("ui.groups.delete", [this] { deleteCurrentGroup(); });
                  }
              });

    b.element({.flags = UI::Flag::ScrollY | UI::Flag::EqualRowHeight,
               .w = UI::Size::grow(),
               .h = UI::Size::grow(),
               .childDirection = UI::ChildDir::Grid,
               .childGap = 20,
               .padding = {8, 8, 12, 12},
               .hAlign = UI::Align::Center,
               .vAlign = UI::Align::Center,
               .id = 1},
              [&] {
                  const bool hasBack = !searching && !currentFolder.empty();
                  const size_t folderCount = searching ? 0 : folders.size();
                  const int total = entryCount();
                  const int first = projectsPerPage * page;
                  for (int i = first; i < total && i - first < projectsPerPage; i++) {
                      const bool isBack = hasBack && i == 0;
                      const int folderIndex = i - (hasBack ? 1 : 0);
                      const bool isFolder = !isBack && folderIndex < (int)folderCount;

                      if (isBack || isFolder) {
                          const std::string target = isBack ? "" : currentFolder + folders[folderIndex] + "/";
                          const std::string label = isBack ? TranslationManager::getTranslation("ui.action.back") : folders[folderIndex];
                          b.element({.flags = UI::Flag::Focusable,
                                     .w = UI::Size::fixed(300),
                                     .h = UI::Size::fit(),
                                     .padding = UI::Padding::axis(8, 12),
                                     .hAlign = UI::Align::Center,
                                     .vAlign = UI::Align::Center,
                                     .style = UI::StyleId::Button,
                                     .onClick = [this, isBack, target, &b] {
                                         if (isBack) {
                                             std::string parent = currentFolder.substr(0, currentFolder.size() - 1);
                                             const size_t slash = parent.find_last_of('/');
                                             loadFolder(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
                                         } else {
                                             loadFolder(target);
                                         }
                                         b.dirty = true;
                                     }},
                                    [&] {
                                        b.text({.text = label, .fontId = 1, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                                    });
                          continue;
                      }

                      const std::string &project = shown[folderIndex - folderCount];
                      const std::string file = baseName(project);
                      std::string label = file.substr(0, file.size() - 4);
                      if (searching && project.size() > file.size()) label = project.substr(0, project.size() - file.size() - 1) + " / " + label;
                      constexpr int tileWidth = 300, tilePadding = 8, iconColumn = 64, iconMinSize = 40, iconGap = 8;
                      const std::string iconPath = icons[folderIndex - folderCount].empty() ? defaultIcon : externalImagePath(icons[folderIndex - folderCount]);
                      const bool hasIcon = !iconPath.empty();
                      b.element({.flags = UI::Flag::Focusable,
                                 .w = UI::Size::fixed(tileWidth),
                                 .h = UI::Size::fit(),
                                 .minH = static_cast<uint16_t>(hasIcon ? iconMinSize + 2 * tilePadding : 0),
                                 .childDirection = hasIcon ? UI::ChildDir::LeftRight : UI::ChildDir::UpDown,
                                 .childGap = iconGap,
                                 .padding = UI::Padding::axis(tilePadding, hasIcon ? tilePadding : 12),
                                 .hAlign = hasIcon ? UI::Align::Start : UI::Align::Center,
                                 .vAlign = UI::Align::Center,
                                 .color = {225, 225, 235, 255},
                                 .style = UI::StyleId::ProjectButton,
                                 .onClick = [project] {
                                     MenuManager::unloadMenu(MenuId::ProjectSettingsMenu);
                                     MenuManager::loadedMenus[MenuId::ProjectSettingsMenu] = std::make_unique<ProjectSettingsMenu>(project);
                                     MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
                                     return;
                                 }},
                                [&] {
                                    if (!hasIcon) {
                                        b.text({.text = label, .fontId = 1, .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                                        return;
                                    }
                                    b.element({.w = UI::Size::square(), .h = UI::Size::grow(), .maxW = iconColumn, .vAlign = UI::Align::Center}, [&] {
                                        b.image({.imagePath = iconPath, .fitSize = iconColumn, .fitBox = true});
                                    });
                                    b.element({.w = UI::Size::fixed(tileWidth - 2 * tilePadding - iconColumn - iconGap)}, [&] {
                                        b.text({.text = label, .fontId = 1, .color = {0, 0, 0, 255}});
                                    });
                                });
                  }

                  b.element({
                                .w = UI::Size::grow(),
                                .childDirection = UI::ChildDir::LeftRight,
                                .childGap = 10,
                                .hAlign = UI::Align::Center,
                                .vAlign = UI::Align::Center,
                            },
                            [&] {
                                if (entryCount() > projectsPerPage) {

                                    if (page != 0)
                                        b.element({
                                                      .flags = UI::Flag::Focusable,
                                                      .w = UI::Size::fixed(32),
                                                      .h = UI::Size::fixed(32),
                                                      .style = UI::StyleId::PageButton,
                                                      .onClick = [&] {
                                                          page--;
                                                          b.dirty = true;
                                                      },
                                                  },
                                                  [&] {
                                                      b.text({.text = "<", .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                                                  });

                                    b.text({
                                        .text = "Page " + std::to_string(page + 1) + "/" + std::to_string(maxPages),
                                        .color = {255, 255, 255, 255},
                                    });

                                    if (page != maxPages - 1)
                                        b.element({
                                                      .flags = UI::Flag::Focusable,
                                                      .w = UI::Size::fixed(32),
                                                      .h = UI::Size::fixed(32),
                                                      .style = UI::StyleId::PageButton,
                                                      .onClick = [&] {
                                                          page++;
                                                          b.dirty = true;
                                                      },
                                                  },
                                                  [&] {
                                                      b.text({.text = ">", .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                                                  });
                                }
                            });
              });
}

void ProjectMenu::noProjects(UI::Builder &b) {
    b.image({.imagePath = "gfx/menu/noProjects.svg", .hAlign = UI::Align::Center});
    b.text({.translation = "ui.projects.noProjects", .color = {255, 255, 255, 255}});
    b.text({.translation = "ui.projects.path", .color = {255, 255, 255, 255}});
    b.text({.text = OS::getScratchFolderLocation(), .color = {255, 255, 255, 255}, .hAlign = UI::Align::Start});
}

void ProjectMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  if (projectFiles.empty() && folders.empty() && currentFolder.empty()) {
                      noProjects(b);
                  } else {
                      buildProjects(b);
                  }
              });
}
