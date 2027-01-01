#include "replaysMenu.hpp"
#include "menuManager.hpp"
#include <input.hpp>
#include <settings.hpp>
#include <translation.hpp>

ReplaysMenu::ReplaysMenu(const std::string &projectPath, std::function<void()> launch) : projectPath(projectPath), launch(std::move(launch)) {
    MenuManager::canChangeTabs = false;
    json = SettingsManager::getConfigSettings();
    refresh();
}

ReplaysMenu::~ReplaysMenu() {
    if (!launched) Replay::cancelPending();
}

void ReplaysMenu::refresh() {
    recordings = Replay::listRecordings(projectPath);
    confirmDelete = -1;
}

void ReplaysMenu::goBack() {
    MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
    MenuManager::canChangeTabs = true;
    MenuManager::toUnload = MenuId::ReplaysMenu;
}

void ReplaysMenu::callback(UI::Builder &b) {
    if (MenuManager::backPressed()) goBack();
}

void ReplaysMenu::rename(size_t index) {
    Input::requestText(TranslationManager::getTranslation("ui.replays.enterName"), [this, index](const std::string &name) {
        if (name.empty() || index >= recordings.size()) return;
        if (Replay::renameRecording(recordings[index].path, name).empty()) return;
        refresh();
    });
}

void ReplaysMenu::play(const Replay::Recording &recording) {
    launched = true;
    Replay::startReplay(recording.path, projectPath, isToggled("ReplayRealTime", true));
    launch();
}

static std::string describe(const Replay::Recording &recording) {
    if (!recording.valid) return TranslationManager::getTranslation("ui.replays.unreadable");
    const int seconds = static_cast<int>(recording.frames / std::max(recording.framerate, 1.0));
    char time[16];
    std::snprintf(time, sizeof(time), "%d:%02d", seconds / 60, seconds % 60);
    return std::string(time) + "  -  " + std::to_string(recording.frames) + " " + TranslationManager::getTranslation("ui.replays.frames");
}

void ReplaysMenu::buildEntry(UI::Builder &b, size_t index) {
    const Replay::Recording &recording = recordings[index];
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .childDirection = UI::ChildDir::LeftRight,
                  .childGap = 10,
                  .padding = UI::Padding::all(8),
                  .vAlign = UI::Align::Center,
                  .color = UI::Theme::palette.scrimLight,
              },
              [&] {
                  b.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::fit(),
                                .childDirection = UI::ChildDir::UpDown,
                                .childGap = 2,
                            },
                            [&] {
                                b.text({.text = recording.name, .color = UI::Theme::palette.text});
                                b.text({.text = describe(recording), .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textMuted});
                            });
                  if (recording.valid) button(b, "ui.replays.play", [this, index] { play(recordings[index]); });
                  button(b, "ui.replays.rename", [this, index] { rename(index); });
                  const bool confirming = confirmDelete == static_cast<int>(index);
                  button(b, confirming ? "ui.replays.confirmDelete" : "ui.replays.delete", [this, index, confirming] {
                      if (!confirming) {
                          confirmDelete = static_cast<int>(index);
                          return;
                      }
                      Replay::deleteRecording(recordings[index].path);
                      refresh();
                  });
              });
}

void ReplaysMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  b.text({.translation = "ui.replays.title", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  button(b, "ui.action.back", [this] { goBack(); });

                  b.element({.flags = UI::Flag::ScrollY,
                             .w = UI::Size::grow(),
                             .h = UI::Size::grow(),
                             .childDirection = UI::ChildDir::UpDown,
                             .childGap = 10,
                             .hAlign = UI::Align::Start,
                             .id = 0xF026},
                            [&] {
                                toggle(b, "ReplayRealTime", "ui.replays.realTime", true, [](bool value) {
                                    sejson::Mut latest = SettingsManager::getConfigSettings();
                                    latest["ReplayRealTime"] = value;
                                    SettingsManager::saveConfigSettings(latest);
                                });
                                b.text({.translation = isToggled("ReplayRealTime", true) ? "ui.replays.realTimeOn" : "ui.replays.realTimeOff", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textMuted});

                                section(b, "ui.replays.saved");
                                if (recordings.empty()) {
                                    b.text({.translation = "ui.replays.none", .fontId = 1, .scale = 0.9, .color = UI::Theme::palette.text});
                                    b.text({.translation = "ui.replays.howTo", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textMuted});
                                }
                                for (size_t i = 0; i < recordings.size(); i++)
                                    buildEntry(b, i);
                            });
              });
}
