#ifdef ENABLE_DOWNLOAD
#include "downloadMenu.hpp"
#include "downloadSheetMenu.hpp"
#include "image.hpp"
#include "theme.hpp"
#include <algorithm>
#include <filesystem.hpp>
#include <log.hpp>
#include <memory>
#include <translation.hpp>

namespace {
constexpr int cardWidth = 300;
constexpr int cardPadding = 8;
constexpr int thumbWidth = cardWidth - 2 * cardPadding;
constexpr int thumbHeight = thumbWidth * 3 / 4;
constexpr int searchDelayMs = 500;
} // namespace

DownloadMenu::DownloadMenu() {
    mutex.init();
    if (!ProjectSources::all().empty()) selectSource(ProjectSources::all().front()->id());
    refreshInstalled();
}

DownloadMenu::~DownloadMenu() {
    cancelFlag = true;
    thread.join();
    evictThumbs();
}

void DownloadMenu::workerMain(void *self) { static_cast<DownloadMenu *>(self)->run(); }

void DownloadMenu::run() {
    ProjectSource *source = ProjectSources::find(workerRequest.source);
    RemoteListResult list;
    if (source) list = source->list(workerRequest);
    else list.error = "No download source available";
    mutex.lock();
    if (outJob == workerJob) {
        outList = list;
        outListed = true;
        outChanged = true;
    }
    mutex.unlock();

    if (list.ok && source) {
        const int width = ProjectSources::cardThumbWidth();
        for (const RemoteProject &project : list.items) {
            if (cancelFlag) break;
            if (!source->fetchThumbnail(project, width, cancelFlag)) continue;
            mutex.lock();
            if (outJob == workerJob) {
                outThumbs.insert(project.id);
                outChanged = true;
            }
            mutex.unlock();
        }
    }

    mutex.lock();
    workerDone = true;
    mutex.unlock();
}

void DownloadMenu::startJob() {
    thread.join();
    workerRequest = request;
    workerJob = ++jobSerial;
    mutex.lock();
    outJob = workerJob;
    outListed = false;
    outChanged = false;
    outList = {};
    outThumbs.clear();
    workerDone = false;
    mutex.unlock();
    cancelFlag = false;
    hasQueued = false;
    state = State::Loading;
    if (!thread.create(workerMain, this, 128 * 1024, 1, -1, "downloadList")) workerMain(this);
}

void DownloadMenu::queue() {
    hasQueued = true;
    cancelFlag = true;
    MenuManager::builder.dirty = true;
}

void DownloadMenu::evictThumbs() {
    if (MenuManager::elements) {
        for (const std::string &path : shownThumbPaths) {
            MenuManager::elements->imageData.erase(externalImagePath(path));
            MenuManager::elements->failedImages.erase(externalImagePath(path));
        }
    }
    shownThumbPaths.clear();
}

void DownloadMenu::refreshInstalled() {
    installed.clear();
    for (InstalledEntry &entry : InstallIndex::load())
        installed[entry.source + "/" + entry.id] = std::move(entry);
    MenuManager::builder.dirty = true;
}

void DownloadMenu::selectSource(const std::string &id) {
    ProjectSource *source = ProjectSources::find(id);
    if (!source) return;
    request.source = id;
    request.page = 1;
    auto saved = sortBySource.find(id);
    if (saved == sortBySource.end()) saved = sortBySource.emplace(id, source->sorts().empty() ? "" : source->sorts().front().id).first;
    request.sort = saved->second;
}

std::string DownloadMenu::sortLabel(ProjectSource &source) const {
    for (const SortOption &option : source.sorts())
        if (option.id == request.sort) return TranslationManager::getTranslation(option.label);
    return "";
}

void DownloadMenu::openProject(const RemoteProject &project) {
    MenuManager::unloadMenu(MenuId::DownloadSheetMenu);
    MenuManager::loadedMenus[MenuId::DownloadSheetMenu] = std::make_unique<DownloadSheetMenu>(project);
    MenuManager::changeMenu(MenuId::DownloadSheetMenu);
}

void DownloadMenu::callback(UI::Builder &b) {
    if (searchPending && searchTimer.hasElapsed(searchDelayMs)) {
        searchPending = false;
        request.query = searchText;
        request.page = 1;
        queue();
    }

    if (hasQueued) {
        mutex.lock();
        const bool idle = workerDone;
        mutex.unlock();
        if (idle) {
            startJob();
            b.dirty = true;
        }
        return;
    }

    mutex.lock();
    const bool changed = outChanged && outJob == jobSerial;
    bool listed = false;
    RemoteListResult list;
    std::set<std::string> thumbs;
    if (changed) {
        listed = outListed;
        if (listed) list = outList;
        thumbs = outThumbs;
        outChanged = false;
    }
    mutex.unlock();
    if (!changed) return;

    if (listed && state == State::Loading) {
        evictThumbs();
        if (list.ok) {
            items = std::move(list.items);
            hasMore = list.hasMore;
            state = State::Ready;
        } else {
            Log::logWarning("Could not load projects: " + list.error);
            state = State::Failed;
        }
    }
    thumbsReady = std::move(thumbs);
    b.dirty = true;
}

void DownloadMenu::build(UI::Builder &b) {
    ProjectSource *source = ProjectSources::find(request.source);
    const std::string heading = source ? source->name() + " - " + sortLabel(*source) : std::string();

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Start,
              },
              [&] {
                  b.text({.text = heading, .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});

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
                                    b.text({.text = label, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                });
                  };

                  b.element({.w = UI::Size::grow(),
                             .h = UI::Size::fit(),
                             .childDirection = UI::ChildDir::LeftRight,
                             .childGap = 10,
                             .hAlign = UI::Align::Center,
                             .vAlign = UI::Align::Center},
                            [&] {
                                if (ProjectSources::all().size() > 1) {
                                    for (ProjectSource *other : ProjectSources::all()) {
                                        const std::string otherId = other->id();
                                        b.element({.flags = UI::Flag::Focusable,
                                                   .w = UI::Size::fit(),
                                                   .h = UI::Size::fit(),
                                                   .padding = UI::Padding::axis(18, 14),
                                                   .hAlign = UI::Align::Center,
                                                   .vAlign = UI::Align::Center,
                                                   .style = otherId == request.source ? UI::StyleId::TogglePressed : UI::StyleId::Button,
                                                   .onClick = [this, otherId] {
                                                       selectSource(otherId);
                                                       queue();
                                                   }},
                                                  [&] {
                                                      b.text({.text = other->name(), .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                                  });
                                    }
                                }
                                if (source && source->sorts().size() > 1) {
                                    actionButton(TranslationManager::getTranslation("ui.sort.label") + ": " + sortLabel(*source), [this, source] {
                                        const std::vector<SortOption> options = source->sorts();
                                        size_t index = 0;
                                        for (size_t i = 0; i < options.size(); i++)
                                            if (options[i].id == request.sort) index = i;
                                        request.sort = options[(index + 1) % options.size()].id;
                                        sortBySource[request.source] = request.sort;
                                        request.page = 1;
                                        queue();
                                    });
                                }
                                b.textField({
                                    .value = &searchText,
                                    .edit = &searchEdit,
                                    .id = 2,
                                    .placeholder = TranslationManager::getTranslation("ui.search.placeholder"),
                                    .maxW = 350,
                                    .onChange = [this] {
                                        searchPending = true;
                                        searchTimer.start();
                                    },
                                });
                            });

                  if (state == State::Loading) {
                      b.text({.translation = "ui.news.loading", .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                      return;
                  }
                  if (state == State::Failed) {
                      b.text({.translation = "ui.download.loadFailed", .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.textError, .hAlign = UI::Align::Center});
                      actionButton(TranslationManager::getTranslation("ui.download.retry"), [this] { queue(); });
                      return;
                  }
                  if (items.empty()) {
                      b.text({.translation = "ui.search.noResults", .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  }

                  b.element({.flags = UI::Flag::ScrollY | UI::Flag::EqualRowHeight,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::Grid,
                             .childGap = 20,
                             .padding = UI::Padding::axis(4, 12),
                             .hAlign = UI::Align::Center,
                             .vAlign = UI::Align::Center,
                             .id = 3},
                            [&] {
                                [[maybe_unused]] const int width = ProjectSources::cardThumbWidth();
                                for (const RemoteProject &project : items) {
                                    const bool hasThumb = thumbsReady.count(project.id) > 0;
                                    const auto entry = installed.find(project.source + "/" + project.id);
                                    b.element({.flags = UI::Flag::Focusable,
                                               .w = UI::Size::fixed(cardWidth),
                                               .h = UI::Size::fit(),
                                               .childDirection = UI::ChildDir::UpDown,
                                               .childGap = 6,
                                               .padding = UI::Padding::all(cardPadding),
                                               .hAlign = UI::Align::Start,
                                               .vAlign = UI::Align::Start,
                                               .color = UI::Theme::palette.card,
                                               .style = UI::StyleId::ProjectButton,
                                               .onClick = [this, project] { openProject(project); }},
                                              [&] {
                                                  b.element({.w = UI::Size::fixed(thumbWidth), .h = UI::Size::fixed(thumbHeight), .color = UI::Theme::palette.panel}, [&] {
#ifdef ENABLE_BITMAP
                                                      if (hasThumb) {
                                                          const std::string path = ProjectSources::thumbnailPath(project, width);
                                                          if (std::find(shownThumbPaths.begin(), shownThumbPaths.end(), path) == shownThumbPaths.end()) shownThumbPaths.push_back(path);
                                                          b.image({.imagePath = externalImagePath(path), .fitSize = thumbWidth});
                                                      }
#endif
                                                  });
                                                  b.text({.text = project.name, .fontId = 1, .color = UI::Theme::palette.textOnCard});
                                                  std::string line = project.author;
                                                  if (entry != installed.end()) line += std::string(line.empty() ? "" : "  -  ") + TranslationManager::getTranslation("ui.download.installed");
                                                  if (!line.empty()) b.text({.text = line, .fontId = 1, .scale = 0.75, .color = UI::Theme::palette.textOnCardMuted});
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
                                              const auto pageButton = [&](const char *label, int delta) {
                                                  b.element({
                                                                .flags = UI::Flag::Focusable,
                                                                .w = UI::Size::fit(),
                                                                .h = UI::Size::fit(),
                                                                .padding = UI::Padding::axis(14, 8),
                                                                .hAlign = UI::Align::Center,
                                                                .vAlign = UI::Align::Center,
                                                                .style = UI::StyleId::Button,
                                                                .onClick = [this, delta] {
                                                                    request.page += delta;
                                                                    queue();
                                                                },
                                                            },
                                                            [&] {
                                                                b.text({.text = label, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                                            });
                                              };
                                              if (request.page > 1) pageButton("<", -1);
                                              if (request.page > 1 || hasMore) b.text({.text = std::to_string(request.page), .color = UI::Theme::palette.text});
                                              if (hasMore) pageButton(">", 1);
                                          });
                            });
              });
}
#endif
