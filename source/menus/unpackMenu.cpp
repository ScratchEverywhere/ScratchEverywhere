#include "unpackMenu.hpp"
#include "log.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "renderer.hpp"
#include "translation.hpp"
#include "types.hpp"
#include "unzip.hpp"
#include <algorithm>
#include <filesystem.hpp>

static void unpackWorker(void *arg) {
    UnpackTask *task = static_cast<UnpackTask *>(arg);

    bool shouldUnpack = false;
    if (FileSystem::fileExists(task->unpackedPath)) {
        if (FileSystem::fileModifiedTime(task->sb3Path) > FileSystem::fileModifiedTime(task->unpackedPath)) {
            shouldUnpack = true;
        }
    } else {
        shouldUnpack = true;
    }

    bool success = true;
    if (shouldUnpack) {
        success = Unzip::extractProject(task->sb3Path, task->unpackedPath, [task](size_t done, size_t total) {
            task->mtx.lock();
            task->doneFiles = done;
            task->totalFiles = total;
            task->mtx.unlock();
        });
    }

    task->mtx.lock();
    task->alreadyUnpacked = !shouldUnpack;
    task->success = success;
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

void UnpackMenu::callback(UI::Builder &b) {
    task.mtx.lock();
    const bool done = task.done;
    const bool success = task.success;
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
              });
}
