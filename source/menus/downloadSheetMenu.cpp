#ifdef ENABLE_DOWNLOAD
#include "downloadSheetMenu.hpp"
#include "downloadMenu.hpp"
#include "image.hpp"
#include "projectMenu.hpp"
#include "projectSettings.hpp"
#include "theme.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem.hpp>
#include <install_index.hpp>
#include <log.hpp>
#include <translation.hpp>

struct MotionPoint {
    float x;
    float y;
};

struct MotionSample {
    float distance;
    MotionPoint point;
};

constexpr std::array<MotionPoint, 7> DOWNLOAD_PATH_POINTS = {{{-72, 52}, {-55, 35}, {-20, 24}, {20, 20}, {60, 26}, {95, 45}, {120, 50}}};

class DownloadMotionPath {
  public:
    DownloadMotionPath() {
        constexpr int samplesPerSegment = 48;
        MotionPoint previous = DOWNLOAD_PATH_POINTS.front();
        samples[0] = {0.0f, previous};
        size_t index = 1;
        for (size_t segment = 0; segment + 1 < DOWNLOAD_PATH_POINTS.size(); ++segment) {
            const MotionPoint p0 = DOWNLOAD_PATH_POINTS[segment == 0 ? 0 : segment - 1];
            const MotionPoint p1 = DOWNLOAD_PATH_POINTS[segment];
            const MotionPoint p2 = DOWNLOAD_PATH_POINTS[segment + 1];
            const MotionPoint p3 = DOWNLOAD_PATH_POINTS[std::min(segment + 2, DOWNLOAD_PATH_POINTS.size() - 1)];
            for (int step = 1; step <= samplesPerSegment; ++step) {
                const float t = static_cast<float>(step) / samplesPerSegment;
                const float t2 = t * t, t3 = t2 * t;
                MotionPoint point{
                    0.5f * (2 * p1.x + (-p0.x + p2.x) * t + (2 * p0.x - 5 * p1.x + 4 * p2.x - p3.x) * t2 + (-p0.x + 3 * p1.x - 3 * p2.x + p3.x) * t3),
                    0.5f * (2 * p1.y + (-p0.y + p2.y) * t + (2 * p0.y - 5 * p1.y + 4 * p2.y - p3.y) * t2 + (-p0.y + 3 * p1.y - 3 * p2.y + p3.y) * t3)};
                length += std::hypot(point.x - previous.x, point.y - previous.y);
                samples[index++] = {length, point};
                previous = point;
            }
        }
    }

    float getLength() const { return length; }

    MotionPoint at(float travelled) const {
        const float distance = std::fmod(std::fmod(travelled, length) + length, length);
        const auto next = std::lower_bound(samples.begin(), samples.end(), distance,
                                           [](const MotionSample &sample, float value) { return sample.distance < value; });
        if (next == samples.begin()) return next->point;
        if (next == samples.end()) return samples.back().point;
        const MotionSample &a = *(next - 1);
        const MotionSample &b = *next;
        const float t = (distance - a.distance) / (b.distance - a.distance);
        return {a.point.x + (b.point.x - a.point.x) * t, a.point.y + (b.point.y - a.point.y) * t};
    }

  private:
    std::array<MotionSample, (DOWNLOAD_PATH_POINTS.size() - 1) * 48 + 1> samples{};
    float length = 0.0f;
};

const DownloadMotionPath downloadMotionPath;

DownloadSheetMenu::DownloadSheetMenu(const RemoteProject &project, bool autoStart) : project(project) {
    mutex.init();
    thumbPath = ProjectSources::thumbnailPath(project, ProjectSources::cardThumbWidth());
    if (!FileSystem::fileExists(thumbPath)) thumbPath.clear();
    const auto entry = InstallIndex::find(project.source, project.id);
    alreadyInstalled = entry.has_value();
    outdated = entry && (InstallIndex::isNewer(project.updated, entry->updated) || InstallIndex::outdated(*entry));
    if (autoStart) start(false);
}

DownloadSheetMenu::~DownloadSheetMenu() {
    progress.requestCancel();
    thread.join();
    MenuManager::canChangeTabs = true;
}

void DownloadSheetMenu::workerMain(void *self) {
    DownloadSheetMenu *menu = static_cast<DownloadSheetMenu *>(self);
    ProjectSource *source = ProjectSources::find(menu->project.source);
    InstallResult outcome;
    if (source) outcome = source->install(menu->project, menu->progress);
    else outcome.error = "No download source available";
    menu->mutex.lock();
    menu->result = std::move(outcome);
    menu->workerDone = true;
    menu->mutex.unlock();
}

void DownloadSheetMenu::start(bool play) {
    thread.join();
    playAfter = play;
    progress.reset();
    mutex.lock();
    workerDone = false;
    mutex.unlock();
    phase = Phase::Downloading;
    pulse.start();
    MenuManager::canChangeTabs = false;
    if (!thread.create(workerMain, this, 128 * 1024, 1, -1, "downloadProject")) workerMain(this);
}

void DownloadSheetMenu::finish() {
    thread.join();
    MenuManager::canChangeTabs = true;

    if (result.ok) {
        InstallIndex::record({project.source, project.id, result.projectPath, project.updated});
        installedPath = result.projectPath;
        alreadyInstalled = true;
        outdated = false;
        phase = Phase::Done;
        if (const auto it = MenuManager::loadedMenus.find(MenuId::ProjectMenu); it != MenuManager::loadedMenus.end() && it->second)
            static_cast<ProjectMenu *>(it->second.get())->refresh();
        if (const auto it = MenuManager::loadedMenus.find(MenuId::DownloadMenu); it != MenuManager::loadedMenus.end() && it->second)
            static_cast<DownloadMenu *>(it->second.get())->refreshInstalled();
        MenuManager::unloadMenu(MenuId::ProjectSettingsMenu);
        if (playAfter) ProjectSettingsMenu::play(installedPath);
    } else if (result.cancelled) {
        phase = Phase::Ready;
    } else {
        Log::logWarning("Download failed: " + result.error);
        phase = Phase::Failed;
    }
}

void DownloadSheetMenu::callback(UI::Builder &b) {
    if (phase == Phase::Downloading) {
        b.dirty = true;
        mutex.lock();
        const bool done = workerDone;
        mutex.unlock();
        if (done) finish();
    }
    if (MenuManager::backPressed()) {
        if (phase == Phase::Downloading) progress.requestCancel();
        else MenuManager::changeMenu(parent());
    }
}

void DownloadSheetMenu::build(UI::Builder &b) {
    const auto button = [&](const std::string &label, std::function<void()> onClick) {
        b.element({.flags = UI::Flag::Focusable,
                   .w = UI::Size::fit(),
                   .h = UI::Size::fit(),
                   .padding = UI::Padding::axis(18, 12),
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
    const auto t = [](const char *key) { return TranslationManager::getTranslation(key); };

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 12,
                  .padding = {5, 5, 15, 5},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.text = project.name, .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  if (phase != Phase::Downloading) button(t("ui.action.back"), [this] { MenuManager::changeMenu(parent()); });

                  b.element({.flags = UI::Flag::ScrollY,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::UpDown,
                             .childGap = 12,
                             .hAlign = UI::Align::Center,
                             .id = 0xF030},
                            [&] {
#ifdef ENABLE_BITMAP
                                if (!thumbPath.empty()) {
                                    b.element({.w = UI::Size::fixed(240), .h = UI::Size::fixed(180), .hAlign = UI::Align::Center}, [&] {
                                        b.image({.imagePath = externalImagePath(thumbPath), .fitSize = 240});
                                    });
                                }
#endif
                                std::string info = project.author;
                                if (project.updated.size() >= 10) info += std::string(info.empty() ? "" : "  -  ") + project.updated.substr(0, 10);
                                if (!project.fileType.empty()) info += std::string(info.empty() ? "" : "  -  ") + project.fileType;
                                if (!info.empty()) b.text({.text = info, .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});

                                if (!project.description.empty()) {
                                    std::string description = project.description;
                                    if (description.size() > 500) description = description.substr(0, 500) + "...";
                                    b.element({.w = UI::Size::grow(),
                                               .maxW = 560,
                                               .childDirection = UI::ChildDir::UpDown,
                                               .padding = UI::Padding::axis(12, 14),
                                               .color = UI::Theme::palette.card},
                                              [&] {
                                                  b.text({.text = description, .fontId = 1, .scale = 0.8f, .color = UI::Theme::palette.textOnCardBody});
                                              });
                                }

                                if (phase == Phase::Downloading) {
                                    const long done = progress.done();
                                    const long total = progress.total();
                                    constexpr uint16_t slotWidth = 64;
                                    constexpr uint16_t stageHeight = 88;
                                    constexpr float motionSpeed = 65.0f;
                                    const float traveled = static_cast<float>(pulse.getTimeMs()) * motionSpeed / 1000.0f;
                                    b.element({.w = UI::Size::fit(),
                                               .h = UI::Size::fixed(stageHeight),
                                               .childDirection = UI::ChildDir::LeftRight,
                                               .hAlign = UI::Align::Center,
                                               .vAlign = UI::Align::Center,
                                               .shiftX = 36},
                                              [&] {
                                                  const auto stationaryImage = [&](const std::string &path, uint16_t fitSize, int16_t shiftX = 0, int16_t shiftY = 0) {
                                                      b.element({.w = UI::Size::fixed(72),
                                                                 .h = UI::Size::fixed(stageHeight),
                                                                 .hAlign = UI::Align::Center,
                                                                 .vAlign = UI::Align::Center,
                                                                 .shiftX = shiftX,
                                                                 .shiftY = shiftY},
                                                                [&] { b.image({.imagePath = path, .fitSize = fitSize, .hAlign = UI::Align::Center}); });
                                                  };
                                                  stationaryImage("gfx/menu/download/folder_bottom.svg", 68, 224);
                                                  b.element({.w = UI::Size::fixed(slotWidth * 3),
                                                             .h = UI::Size::fixed(stageHeight),
                                                             .childDirection = UI::ChildDir::LeftRight},
                                                            [&] {
                                                                const std::array<const char *, 3> paths = {
                                                                    "gfx/menu/download/block.svg",
                                                                    "gfx/menu/download/audio.svg",
                                                                    "gfx/menu/download/img.svg"};
                                                                for (size_t i = 0; i < paths.size(); ++i) {
                                                                    const float phaseDistance = std::fmod(traveled + downloadMotionPath.getLength() * static_cast<float>(i) / paths.size(), downloadMotionPath.getLength());
                                                                    const MotionPoint point = downloadMotionPath.at(phaseDistance);
                                                                    const int16_t shiftX = static_cast<int16_t>(std::lround(point.x + 80.0f - (static_cast<float>(i) + 0.5f) * slotWidth));
                                                                    const int16_t shiftY = static_cast<int16_t>(std::lround(point.y - stageHeight / 2.0f));
                                                                    b.element({.w = UI::Size::fixed(slotWidth),
                                                                               .h = UI::Size::fixed(stageHeight),
                                                                               .hAlign = UI::Align::Center,
                                                                               .vAlign = UI::Align::Center,
                                                                               .shiftX = shiftX,
                                                                               .shiftY = shiftY},
                                                                              [&] { b.image({.imagePath = paths[i], .fitSize = 36, .hAlign = UI::Align::Center}); });
                                                                }
                                                            });
                                                  stationaryImage("gfx/menu/download/internet.svg", 64, -224);
                                                  stationaryImage("gfx/menu/download/folder_top.svg", 75, -108, 7);
                                              });
                                    constexpr int barWidth = 300;
                                    const float fraction = total > 0 ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(total)) : 0.0f;
                                    constexpr int minFill = 12;
                                    constexpr int sweepWidth = 80;
                                    constexpr int sweepMs = 1600;
                                    int offset = 0;
                                    int fill = std::max(minFill, static_cast<int>(barWidth * fraction));
                                    if (total <= 0) {
                                        const float phaseTime = static_cast<float>(pulse.getTimeMs() % sweepMs) / (sweepMs / 2.0f);
                                        offset = static_cast<int>((barWidth - sweepWidth) * (phaseTime > 1.0f ? 2.0f - phaseTime : phaseTime));
                                        fill = sweepWidth;
                                    }
                                    b.element({.w = UI::Size::fixed(barWidth), .h = UI::Size::fixed(16), .childDirection = UI::ChildDir::LeftRight, .style = UI::StyleId::Toggle}, [&] {
                                        if (offset > 0) b.element({.w = UI::Size::fixed(offset), .h = UI::Size::fixed(16)});
                                        b.element({.w = UI::Size::fixed(fill), .h = UI::Size::fixed(16), .style = UI::StyleId::TogglePressed});
                                    });
                                    b.text({.text = progress.countsItems() ? std::to_string(done) + " / " + std::to_string(total) : FileSystem::formatFilesize(done) + (total > 0 ? " / " + FileSystem::formatFilesize(total) : ""), .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                    button(t("ui.action.cancel"), [this] { progress.requestCancel(); });
                                    return;
                                }

                                if (phase == Phase::Failed) {
                                    b.text({.translation = "ui.download.failed", .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.textError, .hAlign = UI::Align::Center});
                                } else if (phase == Phase::Done) {
                                    b.text({.text = t("ui.download.installed") + ": " + installedPath, .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                } else if (alreadyInstalled) {
                                    b.text({.text = t(outdated ? "ui.download.updateAvailable" : "ui.download.installed"), .fontId = 1, .scale = 0.85, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                }

                                b.element({.w = UI::Size::grow(),
                                           .h = UI::Size::fit(),
                                           .childDirection = UI::ChildDir::LeftRight,
                                           .childGap = 10,
                                           .hAlign = UI::Align::Center,
                                           .vAlign = UI::Align::Center},
                                          [&] {
                                              if (phase == Phase::Done) {
                                                  button(t("ui.menu.play"), [this] { ProjectSettingsMenu::play(installedPath); });
                                                  return;
                                              }
                                              button(t(outdated ? "ui.download.update" : "ui.download.download"), [this] { start(false); });
                                              button(t(outdated ? "ui.download.updateAndPlay" : "ui.download.downloadPlay"), [this] { start(true); });
                                          });
                            });
              });
}
#endif
