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
#ifdef __NDS__
bool ProjectMenu::threadsUnavailable = true;
#else
bool ProjectMenu::threadsUnavailable = false;
#endif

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
    auto [it, inserted] = wMeta.try_emplace(path);
    if (inserted) {
        const std::string name = baseName(path);
        const size_t dot = name.find_last_of('.');
        it->second.folded = foldString(name);
        it->second.lowered = lowerCaseUtf8(dot == std::string::npos ? name : name.substr(0, dot));
    }
    return it->second;
}

void ProjectMenu::workerMain(void *self) { static_cast<ProjectMenu *>(self)->runJob(); }

bool ProjectMenu::cancelled() {
    mutex.lock();
    const bool c = cancelFlag;
    mutex.unlock();
    return c;
}

void ProjectMenu::publish(Snapshot &&s) {
    mutex.lock();
    if (hasResult && s.iconsOnly) {
        for (auto &kv : s.icons)
            result.icons[kv.first] = std::move(kv.second);
    } else {
        result = std::move(s);
        hasResult = true;
    }
    mutex.unlock();
}

bool ProjectMenu::scanTree(const std::string &root, const std::string &folder, int depth, std::vector<std::string> &out) {
    if (cancelled()) return false;
    for (const auto &file : Unzip::getProjectFiles(root + folder))
        out.push_back(folder + file);
    if (depth <= 0) return true;
    for (const auto &group : Unzip::getProjectFolders(root + folder))
        if (!scanTree(root, folder + group + "/", depth - 1, out)) return false;
    return true;
}

bool ProjectMenu::sortPaths(const Request &req, std::vector<std::string> &list) {
    for (const auto &path : list) {
        if (cancelled()) return false;
        Meta &m = metaFor(path);
        if ((req.sort == Sort::RecentlyModified || req.sort == Sort::OldestModified) && m.modified < 0)
            m.modified = FileSystem::fileModifiedTime(req.root + path);
        if ((req.sort == Sort::Largest || req.sort == Sort::Smallest) && m.size < 0)
            m.size = FileSystem::getFileSize(req.root + path);
    }

    const auto keyOf = [&](const std::string &p, bool &has) -> long {
        has = true;
        const Meta &m = wMeta.at(p);
        switch (req.sort) {
        case Sort::RecentlyPlayed:
        case Sort::OldestPlayed: {
            const auto it = req.played.find(p);
            has = it != req.played.end();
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
        const auto &fa = wMeta.at(a).folded, &fb = wMeta.at(b).folded;
        return std::lexicographical_compare(fa.begin(), fa.end(), fb.begin(), fb.end());
    };

    const bool descending = req.sort == Sort::RecentlyPlayed || req.sort == Sort::RecentlyModified || req.sort == Sort::Largest;
    std::stable_sort(list.begin(), list.end(), [&](const std::string &a, const std::string &b) {
        if (req.sort == Sort::NameAZ) return byName(a, b);
        if (req.sort == Sort::NameZA) return byName(b, a);
        bool ha, hb;
        const long ka = keyOf(a, ha), kb = keyOf(b, hb);
        if (ha != hb) return ha;
        if (ka != kb) return descending ? ka > kb : ka < kb;
        return byName(a, b);
    });
    return true;
}

void ProjectMenu::runJob() {
    struct Finish {
        ProjectMenu *self;
        ~Finish() {
            self->mutex.lock();
            self->workerDone = true;
            self->mutex.unlock();
        }
    } finish{this};

    const Request &req = activeRequest;
    if (req.fullRefresh) {
        wMeta.clear();
        wIndex.clear();
        wIndexBuilt = false;
        wScanValid = false;
    }

    std::string folder = req.folder;
    if (!folder.empty() && !FileSystem::isDirectory(req.root + folder)) folder.clear();

    if (req.rescan || !wScanValid || wScanFolder != folder) {
        wScanValid = false;
        if (req.rescan) wIndexBuilt = false;
        auto files = Unzip::getProjectFiles(req.root + folder);
        if (cancelled()) return;
        auto dirs = Unzip::getProjectFolders(req.root + folder);
        if (cancelled()) return;
        wFiles = std::move(files);
        wDirs = std::move(dirs);
        wScanFolder = folder;
        wScanValid = true;
    }

    const bool searching = !req.query.empty();
    std::vector<std::string> list;
    if (searching) {
        if (!wIndexBuilt) {
            std::vector<std::string> index;
            if (!scanTree(req.root, "", 4, index)) return;
            wIndex = std::move(index);
            wIndexBuilt = true;
        }
        for (const auto &p : wIndex) {
            if (cancelled()) return;
            if (metaFor(p).lowered.find(req.query) != std::string::npos) list.push_back(p);
        }
    } else {
        for (const auto &f : wFiles)
            list.push_back(folder + f);
    }

    if (!sortPaths(req, list)) return;

    Snapshot s;
    s.requestId = req.id;
    s.folder = folder;
    s.searching = searching;
    s.resetPage = req.resetPage;
    s.projectFiles = wFiles;
    s.folders = wDirs;
    s.shown = list;
    for (const auto &p : list) {
        const auto it = wMeta.find(p);
        if (it != wMeta.end() && it->second.iconResolved) s.icons[p] = it->second.icon;
    }
    publish(std::move(s));

    if (!req.wantIcons) return;
    const auto freshBatch = [&] {
        Snapshot b;
        b.iconsOnly = true;
        b.requestId = req.id;
        return b;
    };
    Snapshot batch = freshBatch();
    for (const auto &p : list) {
        if (cancelled()) return;
        Meta &m = metaFor(p);
        if (m.iconResolved) continue;
        m.icon = Unzip::findProjectIcon(p);
        m.iconResolved = true;
        batch.icons[p] = m.icon;
        if (batch.icons.size() >= 8) {
            publish(std::move(batch));
            batch = freshBatch();
        }
    }
    if (!batch.icons.empty()) publish(std::move(batch));
}

ProjectMenu::ProjectMenu() {
    mutex.init();
    if (!sortLoaded) {
        sortLoaded = true;
        const std::string saved = SettingsManager::getProjectSort();
        for (int i = 0; i < static_cast<int>(Sort::Count); i++)
            if (saved == sortIds[i]) sortMode = static_cast<Sort>(i);
    }
    targetFolder = "";
    request(true, false, true);
}

ProjectMenu::~ProjectMenu() {
    mutex.lock();
    cancelFlag = true;
    mutex.unlock();
    if (workerStarted) thread.join();
}

void ProjectMenu::request(bool rescan, bool fullRefresh, bool resetPage) {
    Request r;
    r.id = ++lastRequestId;
    r.root = OS::getScratchFolderLocation();
    r.folder = targetFolder;
    r.sort = sortMode;
    r.rescan = rescan;
    r.fullRefresh = fullRefresh;
    r.resetPage = resetPage;
#ifdef __PLAYDATE__
    r.wantIcons = true;
#else
    r.wantIcons = !threadsUnavailable;
#endif
    const size_t first = searchText.find_first_not_of(" \t");
    if (first != std::string::npos) {
        const size_t last = searchText.find_last_not_of(" \t");
        r.query = lowerCaseUtf8(searchText.substr(first, last - first + 1));
    }
    if (sortMode == Sort::RecentlyPlayed || sortMode == Sort::OldestPlayed) r.played = SettingsManager::getPlayedTimes();

    if (hasQueued) {
        r.rescan |= queued.rescan;
        r.fullRefresh |= queued.fullRefresh;
        r.resetPage |= queued.resetPage;
    }
    queued = std::move(r);
    hasQueued = true;
    awaitingList = true;

    mutex.lock();
    cancelFlag = true;
    mutex.unlock();
    if (threadsUnavailable) {
        MenuManager::builder.dirty = true;
        return;
    }
    pump();
}

void ProjectMenu::pump() {
    if (workerStarted) {
        mutex.lock();
        const bool done = workerDone;
        mutex.unlock();
        if (!done) return;
        thread.join();
        workerStarted = false;
    }
    if (!hasQueued) return;

    if (threadsUnavailable) {
        if (syncWait < 1) {
            syncWait++;
            return;
        }
        activeRequest = std::move(queued);
        hasQueued = false;
        mutex.lock();
        cancelFlag = false;
        workerDone = false;
        hasResult = false;
        mutex.unlock();
        runJob();
        drain();
        return;
    }

    activeRequest = std::move(queued);
    hasQueued = false;
    mutex.lock();
    cancelFlag = false;
    workerDone = false;
    hasResult = false;
    mutex.unlock();

    if (!thread.create(workerMain, this, 0x20000, 0, -1, "ProjectScan")) {
        threadsUnavailable = true;
        queued = std::move(activeRequest);
#ifndef __PLAYDATE__
        queued.wantIcons = false;
#endif
        hasQueued = true;
        syncWait = 0;
        MenuManager::builder.dirty = true;
        return;
    }
    workerStarted = true;
}

bool ProjectMenu::drain() {
    Snapshot snap;
    mutex.lock();
    const bool ready = hasResult;
    if (ready) {
        snap = std::move(result);
        hasResult = false;
    }
    mutex.unlock();
    if (ready) adopt(std::move(snap));
    return ready;
}

void ProjectMenu::adopt(Snapshot &&s) {
    if (!s.iconsOnly) {
        currentFolder = s.folder;
        targetFolder = s.folder;
        projectFiles = std::move(s.projectFiles);
        folders = std::move(s.folders);
        shown = std::move(s.shown);
        showingSearch = s.searching;
        iconOf.clear();
        everLoaded = true;
        awaitingList = s.requestId != lastRequestId;
        maxPages = std::max(1, (entryCount() + projectsPerPage - 1) / projectsPerPage);
        page = s.resetPage ? 0 : std::min<int>(page, maxPages - 1);
    }
    for (auto &kv : s.icons)
        iconOf[kv.first] = std::move(kv.second);
    MenuManager::builder.dirty = true;
}

const std::string &ProjectMenu::iconFor(const std::string &path) const {
    static const std::string none;
    const auto it = iconOf.find(path);
    return it == iconOf.end() ? none : it->second;
}

void ProjectMenu::navigate(const std::string &folder) {
    targetFolder = folder;
    request(false, false, true);
}

void ProjectMenu::refresh() { request(true, true, false); }
void ProjectMenu::cycleSort() {
    sortMode = static_cast<Sort>((static_cast<int>(sortMode) + 1) % static_cast<int>(Sort::Count));
    SettingsManager::setProjectSort(sortIds[static_cast<int>(sortMode)]);
    request(false, false, true);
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
    navigate(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
}

int ProjectMenu::entryCount() const {
    return showingSearch ? shown.size() : folders.size() + shown.size();
}

void ProjectMenu::callback(UI::Builder &b) {
    drain();
    pump();
    if (!currentFolder.empty() && !b.isEditingText() && MenuManager::backPressed()) {
        goUp();
        b.dirty = true;
    }
}

void ProjectMenu::buildProjects(UI::Builder &b) {
    const bool searching = showingSearch;
    std::string title = std::to_string(shown.size()) + " " + TranslationManager::getTranslation("ui.menu.projects");
    if (!currentFolder.empty() && !searching) title = currentFolder.substr(0, currentFolder.size() - 1) + " - " + title;
    if (awaitingList) title += " ...";
    b.text({.text = title, .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});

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
                      b.text({.text = TranslationManager::getTranslation(label), .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  });
    };

    const bool groupIsEmpty = !searching && !currentFolder.empty() && entryCount() == 0;
    if (groupIsEmpty)
        b.text({.text = TranslationManager::getTranslation("ui.groups.empty"), .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
    else if (searching && shown.empty())
        b.text({.text = TranslationManager::getTranslation("ui.search.noResults"), .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});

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
                      .onChange = [this] { request(false, false, true); },
                  });

                  if (currentFolder.empty()) {
                      actionButton("ui.groups.new", [this] {
                          Input::requestText(TranslationManager::getTranslation("ui.groups.enterName"), [this](const std::string &answer) {
                              const std::string name = Unzip::sanitizeGroupName(answer);
                              if (name.empty()) return;
                              const auto err = FileSystem::createDirectory(OS::getScratchFolderLocation() + name + "/");
                              if (!err.has_value()) {
                                  Log::logError("Failed to create group: " + err.error());
                                  return;
                              }
                              targetFolder = "";
                              request(true, false, true);
                          });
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
                                         navigate(target);
                                         b.dirty = true;
                                     }},
                                    [&] {
                                        b.text({.text = folders[folderIndex], .fontId = 1, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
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
                                                      b.text({.text = "<", .color = UI::Theme::palette.textOnCard, .hAlign = UI::Align::Center});
                                                  });

                                    b.text({
                                        .text = "Page " + std::to_string(page + 1) + "/" + std::to_string(maxPages),
                                        .color = UI::Theme::palette.text,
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
                                                      b.text({.text = ">", .color = UI::Theme::palette.textOnCard, .hAlign = UI::Align::Center});
                                                  });
                                }
                            });
              });
}

void ProjectMenu::noProjects(UI::Builder &b) {
    b.image({.imagePath = "gfx/menu/noProjects.svg", .hAlign = UI::Align::Center});
    b.text({.translation = "ui.projects.noProjects", .color = UI::Theme::palette.text});
    b.text({.translation = "ui.projects.path", .color = UI::Theme::palette.text});
    b.text({.text = OS::getScratchFolderLocation(), .color = UI::Theme::palette.text, .hAlign = UI::Align::Start});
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
                  if (!everLoaded) {
                      b.text({.translation = "ui.news.loading", .fontId = 1, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  } else if (projectFiles.empty() && folders.empty() && currentFolder.empty()) {
                      noProjects(b);
                  } else {
                      buildProjects(b);
                  }
              });
}
