#include "saveStateManagerMenu.hpp"
#include "menuManager.hpp"
#include "translation.hpp"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem.hpp>
#include <image.hpp>

static std::string managedSaveTimestamp(uint64_t timestamp) {
    if (timestamp == 0) return TranslationManager::getTranslation("ui.pause.unknownTime");

    const std::time_t value = static_cast<std::time_t>(timestamp);
    std::tm local{};
#if defined(_WIN32) && !defined(__XBOX__)
    if (localtime_s(&local, &value) != 0) {
        return TranslationManager::getTranslation("ui.pause.unknownTime");
    }
#else
    if (localtime_r(&value, &local) == nullptr) {
        return TranslationManager::getTranslation("ui.pause.unknownTime");
    }
#endif

    char text[64];
    if (std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local) == 0) {
        return TranslationManager::getTranslation("ui.pause.unknownTime");
    }
    return text;
}

void SaveStateManagerMenu::callback(UI::Builder &b) {
    if (MenuManager::backPressed()) {
        MenuManager::changeMenu(MenuId::GlobalSettingsMenu);
        return;
    }
}

void SaveStateManagerMenu::build(UI::Builder &b) {
    const std::vector<RuntimeSaveState::Metadata> saves = RuntimeSaveState::listAllSlots();
    b.element({.w = UI::Size::grow(),
               .h = UI::Size::grow(),
               .childDirection = UI::ChildDir::UpDown,
               .childGap = 12,
               .padding = {8, 8, 15, 0}},
              [&] {
        b.text({.translation = "ui.settings.saveStateManager",
                .scale = 1.15,
                .color = {255, 255, 255, 255},
                .hAlign = UI::Align::Center});
        button(b,
               "ui.action.back",
               [] { MenuManager::changeMenu(MenuId::GlobalSettingsMenu); },
               true);

        if (saves.empty()) {
            b.text({.translation = "ui.settings.noManagedSaveStates",
                    .fontId = 1,
                    .scale = 0.85,
                    .color = {220, 220, 220, 255},
                    .hAlign = UI::Align::Center});
            return;
        }

        b.element({.flags = UI::Flag::ScrollY,
                   .w = UI::Size::grow(),
                   .h = UI::Size::grow(),
                   .childDirection = UI::ChildDir::UpDown,
                   .childGap = 10,
                   .id = 0xF041},
                  [&] {
            std::string previousProject;
            for (const RuntimeSaveState::Metadata &save : saves) {
                if (save.projectReference != previousProject) {
                    previousProject = save.projectReference;
                    b.element({.w = UI::Size::grow(),
                               .h = UI::Size::fit(),
                               .padding = UI::Padding::all(7),
                               .color = {0, 0, 0, 90}},
                              [&] {
                        b.text({.text = save.projectReference,
                                .fontId = 1,
                                .scale = 0.8,
                                .color = {255, 255, 255, 255}});
                        if (save.projectMissing) {
                            b.text({.translation = "ui.settings.saveStateProjectMissing",
                                    .fontId = 1,
                                    .scale = 0.75,
                                    .color = {255, 190, 130, 255}});
                        }
                    });
                }
                b.element({.w = UI::Size::grow(),
                           .h = UI::Size::fit(),
                           .childDirection = UI::ChildDir::LeftRight,
                           .childGap = 8,
                           .padding = UI::Padding::all(7),
                           .vAlign = UI::Align::Center,
                           .color = {0, 0, 0, 55}},
                          [&] {
                    if (FileSystem::fileExists(save.thumbnailPath)) {
                        b.element({.w = UI::Size::fixed(100),
                                   .h = UI::Size::fixed(56)},
                                  [&] {
                            b.image({.imagePath = externalImagePath(save.thumbnailPath),
                                     .fitSize = 100,
                                     .fitBox = true});
                        });
                    }

                    b.element({.w = UI::Size::grow(),
                               .h = UI::Size::fit(),
                               .childDirection = UI::ChildDir::UpDown,
                               .childGap = 3},
                              [&] {
                        const std::string title = save.displayName.empty()
                                                      ? TranslationManager::getTranslation("ui.pause.slot") + " " +
                                                            std::to_string(save.slot)
                                                      : save.displayName;
                        b.text({.text = title, .color = {255, 255, 255, 255}});
                        b.text({.text = managedSaveTimestamp(save.timestamp),
                                .fontId = 1,
                                .scale = 0.7,
                                .color = {210, 210, 210, 255}});
                        if (!save.contentMatches) {
                            b.text({.translation = save.contentHashKnown
                                                       ? "ui.settings.saveStateProjectChanged"
                                                       : "ui.settings.saveStateUnverified",
                                    .fontId = 1,
                                    .scale = 0.7,
                                    .color = {255, 190, 130, 255}});
                        }
                    });

                    const bool confirming = confirmDeletePath == save.savePath;
                    button(b,
                           confirming ? "ui.settings.confirmDeleteSaveState" : "ui.pause.deleteSaveState",
                           [this, &b, save, confirming] {
                               if (!confirming) {
                                   confirmDeletePath = save.savePath;
                                   return;
                               }
                               RuntimeSaveState::deleteSaveFile(save.savePath);
                               confirmDeletePath.clear();
                               b.dirty = true;
                           });
                    if (confirming) {
                        button(b, "ui.action.cancel", [this, &b] {
                            confirmDeletePath.clear();
                            b.dirty = true;
                        });
                    }
                });
            }
        });
    });
}
