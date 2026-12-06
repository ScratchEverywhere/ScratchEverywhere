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

static void unpackWorker(void *arg) {
    UnpackTask *task = static_cast<UnpackTask *>(arg);

    const std::string marker = task->unpackedPath + "/.unpacking";

    bool shouldUnpack = false;
    if (FileSystem::fileExists(task->unpackedPath)) {
        if (FileSystem::fileExists(marker) || FileSystem::fileModifiedTime(task->sb3Path) > FileSystem::fileModifiedTime(task->unpackedPath)) {
            shouldUnpack = true;
        }
    } else {
        shouldUnpack = true;
    }

    bool success = true;
    bool aborted = false;
    if (shouldUnpack) {
        const auto madeFolder = FileSystem::createDirectory(task->unpackedPath + "/");
        if (madeFolder.has_value()) {
            if (FILE *markerFile = std::fopen(marker.c_str(), "wb")) std::fclose(markerFile);
        }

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

        if (success) {
            std::remove(marker.c_str());
        } else if (aborted) {
            FileSystem::removeDirectory(task->unpackedPath);
        }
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

    const std::string projectName = projectPath.substr(0, projectPath.size() - 4);
    unpackedPath = OS::getScratchFolderLocation() + "cache/" + projectName;

    task.sb3Path = OS::getScratchFolderLocation() + projectPath;
    task.unpackedPath = unpackedPath;
    task.mtx.init();

    if (thread.create(unpackWorker, &task, 32 * 1024, 1, -1, "UnpackThread")) {
        threadStarted = true;
    } else {
        unpackWorker(&task);
    }
}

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
    if (Input::keyHeldDuration["b"] == 1) requestCancel();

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
                      .text = TranslationManager::getTranslation("ui.unpack.wait"),
                      .color = {255, 255, 255, 255},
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
                          .color = {255, 255, 255, 255},
                          .hAlign = UI::Align::Center,
                      });
                  }
                  b.text({
                      .text = TranslationManager::getTranslation("ui.unpack.warning"),
                      .color = {255, 255, 255, 255},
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
                                    .text = TranslationManager::getTranslation("ui.action.cancel"),
                                    .color = {255, 255, 255, 255},
                                    .hAlign = UI::Align::Center,
                                });
                            });
              });
}
