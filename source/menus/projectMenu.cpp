#include "projectMenu.hpp"
#include "filesystem.hpp"
#include "image.hpp"
#include "input.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "projectSettings.hpp"
#include "projectTile.hpp"
#include "theme.hpp"
#include "types.hpp"
#include "utf8.hpp"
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

static std::string baseName(const std::string &path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

static uint32_t foldCase(uint32_t c) {
    if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7)) return c + 32;
    if (c >= 0x100 && c <= 0x17F) {
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) ? c + 1 : c;
        if (c == 0x130 || c == 0x138 || c == 0x149 || c == 0x17F) return c;
        return (c & 1) ? c : c + 1;
    }
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

static std::vector<uint32_t> foldString(const std::string &text) {
    std::vector<uint32_t> cps = utf8::decode(text);
    for (auto &c : cps)
        c = foldCase(c);
    return cps;
}

static std::string lowerCaseUtf8(const std::string &text) {
    std::string out;
    for (uint32_t c : foldString(text)) {
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

ProjectMenu::Meta &ProjectMenu::metaFor(const std::string &path) {
    auto [it, inserted] = meta.try_emplace(path);
    if (inserted) {
        const std::string name = baseName(path);
        it->second.folded = foldString(name);
        it->second.lowered = lowerCaseUtf8(name.substr(0, name.size() - 4));
    }
    return it->second;
}

const std::string &ProjectMenu::iconFor(const std::string &path) {
#if defined(__NDS__)
    static const std::string none;
    return none;
#else
    Meta &m = metaFor(path);
    if (!m.iconResolved) {
        m.icon = Unzip::findProjectIcon(path);
        m.iconResolved = true;
    }
    return m.icon;
#endif
}

void ProjectMenu::sortProjects() {
    const std::string root = OS::getScratchFolderLocation();
    const bool byPlayed = sortMode == Sort::RecentlyPlayed || sortMode == Sort::OldestPlayed;
    const auto played = byPlayed ? SettingsManager::getPlayedTimes() : std::unordered_map<std::string, long>{};

    for (const auto &path : shown) {
        Meta &m = metaFor(path);
        if ((sortMode == Sort::RecentlyModified || sortMode == Sort::OldestModified) && m.modified < 0)
            m.modified = FileSystem::fileModifiedTime(root + path);
        if ((sortMode == Sort::Largest || sortMode == Sort::Smallest) && m.size < 0)
            m.size = FileSystem::getFileSize(root + path);
    }

    const auto keyOf = [&](const std::string &p, bool &has) -> long {
        has = true;
        const Meta &m = meta.at(p);
        switch (sortMode) {
        case Sort::RecentlyPlayed:
        case Sort::OldestPlayed: {
            const auto it = played.find(p);
            has = it != played.end();
            return has ? it->second : 0;
        }
        case Sort::RecentlyModified:
        case Sort::OldestModified:
            return m.modified;
        case Sort::Largest:
        case Sort::Smallest:
            return m.size;
        default:
            return 0;
        }
    };
    const auto byName = [&](const std::string &a, const std::string &b) {
        const auto &fa = meta.at(a).folded, &fb = meta.at(b).folded;
        return std::lexicographical_compare(fa.begin(), fa.end(), fb.begin(), fb.end());
    };

    const bool descending = sortMode == Sort::RecentlyPlayed || sortMode == Sort::RecentlyModified || sortMode == Sort::Largest;
    std::stable_sort(shown.begin(), shown.end(), [&](const std::string &a, const std::string &b) {
        if (sortMode == Sort::NameAZ) return byName(a, b);
        if (sortMode == Sort::NameZA) return byName(b, a);
        bool ha, hb;
        const long ka = keyOf(a, ha), kb = keyOf(b, hb);
        if (ha != hb) return ha;
        if (ka != kb) return descending ? ka > kb : ka < kb;
        return byName(a, b);
    });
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
    loadFolder("");
}

bool ProjectMenu::isSearching() const {
    return searchText.find_first_not_of(" \t") != std::string::npos;
}

int ProjectMenu::entryCount() const {
    if (isSearching()) return shown.size();
    return folders.size() + shown.size();
}

void ProjectMenu::collectMatches(const std::string &folder, std::vector<std::string> &out, int depth) const {
    const auto lowerCase = [](const std::string &text) { return lowerCaseUtf8(text); };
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
    const auto err = FileSystem::removeDirectory(OS::getScratchFolderLocation() + currentFolder);
    if (!err.has_value()) {
        Log::logError("Failed to delete group: " + err.error());
    }
    goUp();
}

void ProjectMenu::goUp() {
    std::string parent = currentFolder.substr(0, currentFolder.size() - 1);
    const size_t slash = parent.find_last_of('/');
    loadFolder(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
}

void ProjectMenu::callback(UI::Builder &b) {
    if (!currentFolder.empty() && !b.isEditingText() && MenuManager::backPressed()) {
        goUp();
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
                   .padding = UI::Padding::axis(18, 14),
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

    const bool groupIsEmpty = !searching && !currentFolder.empty() && entryCount() == 0;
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
                  if (!searching && !currentFolder.empty()) actionButton("ui.action.back", [this] { goUp(); });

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
                          const auto err = FileSystem::createDirectory(OS::getScratchFolderLocation() + name + "/");
                          if (!err.has_value()) {
                              Log::logError("Failed to create group: " + err.error());
                              return;
                          }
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
               .padding = UI::Padding::axis(4, 12),
               .hAlign = UI::Align::Center,
               .vAlign = UI::Align::Center,
               .id = 1},
              [&] {
                  const size_t folderCount = searching ? 0 : folders.size();
                  const int total = entryCount();
                  const int first = projectsPerPage * page;
                  for (int i = first; i < total && i - first < projectsPerPage; i++) {
                      const int folderIndex = i;

                      if (folderIndex < (int)folderCount) {
                          const std::string target = currentFolder + folders[folderIndex] + "/";
                          b.element({.flags = UI::Flag::Focusable,
                                     .w = UI::Size::fixed(300),
                                     .h = UI::Size::fit(),
                                     .padding = UI::Padding::axis(8, 12),
                                     .hAlign = UI::Align::Center,
                                     .vAlign = UI::Align::Center,
                                     .style = UI::StyleId::Button,
                                     .onClick = [this, target, &b] {
                                         loadFolder(target);
                                         b.dirty = true;
                                     }},
                                    [&] {
                                        b.text({.text = folders[folderIndex], .fontId = 1, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                                    });
                          continue;
                      }

                      const std::string &project = shown[folderIndex - folderCount];
                      const std::string file = baseName(project);
                      std::string label = file.substr(0, file.size() - 4);
                      if (searching && project.size() > file.size()) label = project.substr(0, project.size() - file.size() - 1) + " / " + label;
                      ProjectTile::build(b, label, iconFor(project), [project] {
                          MenuManager::unloadMenu(MenuId::ProjectSettingsMenu);
                          MenuManager::loadedMenus[MenuId::ProjectSettingsMenu] = std::make_unique<ProjectSettingsMenu>(project);
                          MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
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
