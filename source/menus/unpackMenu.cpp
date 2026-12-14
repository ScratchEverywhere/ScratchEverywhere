#include "unpackMenu.hpp"
#include "input.hpp"
#include "log.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "renderer.hpp"
#include "translation.hpp"
#include "types.hpp"
#include "unzip.hpp"
#include <algorithm>
#include <cstdio>
#include <filesystem.hpp>

static bool needsUnpack(const UnpackTask &task) {
    const std::string marker = task.unpackedPath + "/.unpacking";
    if (!FileSystem::fileExists(task.unpackedPath)) return true;
    return FileSystem::fileExists(marker) || FileSystem::fileModifiedTime(task.sb3Path) > FileSystem::fileModifiedTime(task.unpackedPath);
}

static void markUnpackStarted(const UnpackTask &task) {
    const auto madeFolder = FileSystem::createDirectory(task.unpackedPath + "/");
    if (madeFolder.has_value()) {
        if (FILE *markerFile = std::fopen((task.unpackedPath + "/.unpacking").c_str(), "wb")) std::fclose(markerFile);
    }
}

static void markUnpackFinished(const UnpackTask &task, bool success, bool aborted) {
    if (success) {
        std::remove((task.unpackedPath + "/.unpacking").c_str());
    } else if (aborted) {
        const auto err = FileSystem::removeDirectory(task.unpackedPath);
        if (!err.has_value()) {
            Log::logError("Failed to delete unpacked project: " + err.error());
        }
    }
}

static void unpackWorker(void *arg) {
    UnpackTask *task = static_cast<UnpackTask *>(arg);

    const bool shouldUnpack = needsUnpack(*task);

    bool success = true;
    bool aborted = false;
    if (shouldUnpack) {
        markUnpackStarted(*task);

        success = Unzip::extractProject(task->sb3Path, task->unpackedPath, [task](size_t done, size_t total) {
            task->mtx.lock();
            task->doneFiles = done;
            task->totalFiles = total;
            const bool keepGoing = !task->cancel;
            task->mtx.unlock();
            return keepGoing;
        });

        task->mtx.lock();
        aborted = task->cancel;
        task->mtx.unlock();

        markUnpackFinished(*task, success, aborted);
    }

    task->mtx.lock();
    task->alreadyUnpacked = !shouldUnpack;
    task->success = success;
    task->aborted = aborted;
    task->done = true;
    task->mtx.unlock();
}

UnpackMenu::UnpackMenu(const std::string &projectPath) {
    MenuManager::canChangeTabs = false;
    this->projectPath = projectPath;

    unpackedPath = Unzip::unpackedFolderFor(projectPath);

    task.sb3Path = OS::getScratchFolderLocation() + projectPath;
    task.unpackedPath = unpackedPath;
    task.mtx.init();

#ifndef __PLAYDATE__
    if (thread.create(unpackWorker, &task, 32 * 1024, 1, -1, "UnpackThread")) {
        threadStarted = true;
    } else {
        unpackWorker(&task);
    }
#endif
}

#ifdef __PLAYDATE__
void UnpackMenu::step() {
    task.mtx.lock();
    const bool finished = task.done;
    task.mtx.unlock();
    if (finished) return;
    if (framesShown++ < 2) return;

    if (!task.started) {
        task.started = true;
        if (!needsUnpack(task)) {
            task.alreadyUnpacked = true;
            task.success = true;
            task.done = true;
            return;
        }
        markUnpackStarted(task);
    }

    const auto status = Unzip::extractProjectStep(task.sb3Path, task.unpackedPath, task.nextFile, task.totalFiles, 1500, [this] {
        task.mtx.lock();
        const bool cancel = task.cancel;
        task.mtx.unlock();
        return cancel;
    });
    task.doneFiles = task.nextFile;

    switch (status) {
    case Unzip::ExtractStatus::Working:
        return;
    case Unzip::ExtractStatus::Done:
        task.success = true;
        break;
    case Unzip::ExtractStatus::Cancelled:
        task.aborted = true;
        task.success = false;
        break;
    case Unzip::ExtractStatus::Failed:
        task.success = false;
        break;
    }
    markUnpackFinished(task, task.success, task.aborted);
    task.done = true;
}
#endif

UnpackMenu::~UnpackMenu() {
    if (threadStarted) {
        thread.join();
    }
    MenuManager::canChangeTabs = true;
}

void UnpackMenu::requestCancel() {
    task.mtx.lock();
    task.cancel = true;
    task.mtx.unlock();
}

void UnpackMenu::callback(UI::Builder &b) {
    if (MenuManager::backPressed()) requestCancel();
#ifdef __PLAYDATE__
    step();
#endif

    task.mtx.lock();
    const bool done = task.done;
    const bool success = task.success;
    const bool aborted = task.aborted;
    const bool alreadyUnpacked = task.alreadyUnpacked;
    task.mtx.unlock();

    b.dirty = true;

    if (!done) return;

    if (success) {
        if (alreadyUnpacked) {
            Log::log("Unpacked project already exists, no need to unpack");
        }
        Unzip::filePath = unpackedPath;
        MenuManager::projectPendingLoad = true;
        MenuManager::toUnload = MenuId::UnpackMenu;
    } else if (aborted) {
        Log::log("Unpacking aborted.");
        MenuManager::changeMenu(MenuManager::lastMenu);
        MenuManager::toUnload = MenuId::UnpackMenu;
    } else {
        Log::logError("Failed to unpack project!");
        MenuManager::changeMenu(MenuId::ProjectMenu);
        MenuManager::toUnload = MenuId::UnpackMenu;
    }
}

void UnpackMenu::build(UI::Builder &b) {
    task.mtx.lock();
    const size_t doneFiles = task.doneFiles;
    const size_t totalFiles = task.totalFiles;
    task.mtx.unlock();

    constexpr int barWidth = 300;
    const float fraction = totalFiles > 0 ? std::min(1.0f, static_cast<float>(doneFiles) / static_cast<float>(totalFiles)) : 0.0f;
    const int fillWidth = static_cast<int>(barWidth * fraction);

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childDirection = UI::ChildDir::UpDown,
                  .childGap = 12,
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({
                      .translation = "ui.unpack.wait",
                      .color = UI::Theme::palette.text,
                      .hAlign = UI::Align::Center,
                  });

                  b.element({
                                .w = UI::Size::fixed(barWidth),
                                .h = UI::Size::fixed(16),
                                .style = UI::StyleId::Toggle,
                            },
                            [&] {
                                if (fillWidth > 8) {
                                    b.element({
                                        .w = UI::Size::fixed(fillWidth),
                                        .h = UI::Size::fixed(16),
                                        .style = UI::StyleId::TogglePressed,
                                    });
                                }
                            });

                  if (totalFiles > 0) {
                      b.text({
                          .text = std::to_string(doneFiles) + " / " + std::to_string(totalFiles),
                          .fontId = 1,
                          .scale = 0.85f,
                          .color = UI::Theme::palette.text,
                          .hAlign = UI::Align::Center,
                      });
                  }
                  b.text({
                      .translation = "ui.unpack.warning",
                      .color = UI::Theme::palette.text,
                      .hAlign = UI::Align::Center,
                  });

                  b.element({
                                .flags = UI::Flag::Focusable,
                                .w = UI::Size::fit(),
                                .h = UI::Size::fit(),
                                .padding = UI::Padding::axis(24, 10),
                                .hAlign = UI::Align::Center,
                                .vAlign = UI::Align::Center,
                                .style = UI::StyleId::Button,
                                .onClick = [this] { requestCancel(); },
                            },
                            [&] {
                                b.text({
                                    .translation = "ui.action.cancel",
                                    .color = UI::Theme::palette.text,
                                    .hAlign = UI::Align::Center,
                                });
                            });
              });
}
