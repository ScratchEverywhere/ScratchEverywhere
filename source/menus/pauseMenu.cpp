#include "pauseMenu.hpp"
#include "ingameMenu.hpp"
#include "menuManager.hpp"
#include "translation.hpp"
#include <algorithm>
#include <audiostack.hpp>
#include <cmath>
#include <ctime>
#include <filesystem.hpp>
#include <icon_snapshot.hpp>
#include <image.hpp>
#include <input.hpp>
#include <replay.hpp>
#include <runtime.hpp>
#include <runtime/save_state.hpp>

PauseMenu::PauseMenu() {
    stepped = Replay::consumeStepPause();
    if (stepped) slideStarted = slideDone = true;
    if (!stepped && Replay::status().mode != Replay::Status::Mode::Replaying) Scratch::freeUnusedCostumeImages();
    MenuManager::canChangeTabs = false;
    gameControls = Input::inputControls;
    Input::applyControls();

    Mixer::setAllStreamsPaused(true);
}

PauseMenu::~PauseMenu() {
    Input::inputControls = std::move(gameControls);
    Mixer::setAllStreamsPaused(false);
}

void PauseMenu::pauseToggle(UI::Builder &b, const std::string &name, bool &value) {
    b.element({.flags = UI::Flag::Focusable,
               .w = UI::Size::grow(),
               .h = UI::Size::fit(),
               .childDirection = UI::ChildDir::LeftRight,
               .childGap = 5,
               .padding = UI::Padding::axis(5, 5),
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::TransparentButton,
               .onClick = [&value, &b] {
                   value = !value;
                   b.dirty = true;
               }},
              [&] {
                  b.element({
                      .w = UI::Size::fixed(48),
                      .h = UI::Size::fixed(32),
                      .style = value ? UI::StyleId::TogglePressed : UI::StyleId::Toggle,
                      .id = static_cast<uint16_t>(0x8000 | (std::hash<std::string>{}(name) & 0x7FFF)),
                  });
                  b.text({.translation = name,
                          .color = UI::Theme::palette.text,
                          .hAlign = UI::Align::Start});
              });
}

void PauseMenu::callback(UI::Builder &b) {
    IngameMenu::measureOverlay(b);
    if (showingSaveStates && MenuManager::backPressed()) {
        if (confirmDeleteSlot != 0) confirmDeleteSlot = 0;
        else showingSaveStates = false;
        b.dirty = true;
        return;
    }
    if (slideDone) return;
    if (!slideStarted) {
        slideStarted = true;
        slideTimer.start();
    }
    const float t = std::min(1.0f, static_cast<float>(slideTimer.getTimeMs()) / SLIDE_MS);
    const float eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
    if (UI::ScrollState *state = MenuManager::elements->findOrCreateScroll(SIDEBAR_SCROLL_ID)) {
        state->x = static_cast<int16_t>(std::lround((1.0f - eased) * SIDEBAR_WIDTH * b.scale));
        MenuManager::elements->resolveScroll();
    }
    if (t >= 1.0f) slideDone = true;
}

static std::string clockText(double seconds) {
    const int total = static_cast<int>(seconds);
    char text[16];
    std::snprintf(text, sizeof(text), "%d:%02d", total / 60, total % 60);
    return text;
}

void PauseMenu::replayControls(UI::Builder &b, const Replay::Status &status) {
    b.text({.text = TranslationManager::getTranslation("ui.pause.frame") + " " + std::to_string(status.frame) + " / " + std::to_string(status.totalFrames) + "  (" + clockText(status.seconds) + " / " + clockText(status.totalSeconds) + ")",
            .fontId = 1,
            .scale = 0.8,
            .color = UI::Theme::palette.text,
            .hAlign = UI::Align::Center});
    button(
        b, "ui.pause.step", [&] {
            Replay::stepFrames(1);
            shouldUnpause = true;
        },
        true);
    button(
        b, "ui.pause.step10", [&] {
            Replay::stepFrames(10);
            shouldUnpause = true;
        },
        true);

    if (!status.realTime) return;
    const std::string speed = status.speed > 0 ? ([&] {
        char text[16];
        std::snprintf(text, sizeof(text), "%gx", status.speed);
        return std::string(text);
    })()
                                               : TranslationManager::getTranslation("ui.pause.speedMax");
    auto stepper = [&](const std::string &label, int direction) {
        b.element({.flags = UI::Flag::Focusable,
                   .w = UI::Size::fixed(48),
                   .h = UI::Size::fit(),
                   .padding = UI::Padding::all(8),
                   .hAlign = UI::Align::Center,
                   .style = UI::StyleId::Button,
                   .onClick = [direction, &b] {
                       Replay::changeSpeed(direction);
                       b.dirty = true;
                   }},
                  [&] { b.text({.text = label, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center}); });
    };
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .childDirection = UI::ChildDir::LeftRight,
                  .childGap = 8,
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  stepper("-", -1);
                  b.element({.w = UI::Size::grow(), .h = UI::Size::fit(), .hAlign = UI::Align::Center}, [&] {
                      b.text({.text = TranslationManager::getTranslation("ui.pause.speed") + ": " + speed, .fontId = 1, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                  });
                  stepper("+", 1);
              });
}

static std::string saveStateResultText(RuntimeSaveState::Result result) {
    switch (result) {
    case RuntimeSaveState::Result::Ok:
        return TranslationManager::getTranslation("ui.pause.saveStateReady");
    case RuntimeSaveState::Result::MissingProject:
        return TranslationManager::getTranslation("ui.pause.saveStateNoProject");
    case RuntimeSaveState::Result::IoError:
        return TranslationManager::getTranslation("ui.pause.saveStateIoError");
    case RuntimeSaveState::Result::Corrupt:
        return TranslationManager::getTranslation("ui.pause.saveStateCorrupt");
    case RuntimeSaveState::Result::UnsupportedVersion:
        return TranslationManager::getTranslation("ui.pause.saveStateUnsupported");
    case RuntimeSaveState::Result::ProjectMismatch:
        return TranslationManager::getTranslation("ui.pause.saveStateProjectMismatch");
    case RuntimeSaveState::Result::InvalidRuntime:
        return TranslationManager::getTranslation("ui.pause.saveStateInvalid");
    }
    return TranslationManager::getTranslation("ui.pause.saveStateUnknownError");
}

static std::string saveSlotTimestamp(uint64_t timestamp) {
    if (timestamp == 0) return "Unknown time";
    std::time_t t = static_cast<std::time_t>(timestamp);
    std::tm tmValue{};
#if defined(_WIN32) && !defined(__XBOX__)
    if (localtime_s(&tmValue, &t) != 0) return "Unknown time";
#else
    if (localtime_r(&t, &tmValue) == nullptr) return "Unknown time";
#endif
    char text[64];
    if (std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &tmValue) == 0) return "Unknown time";
    return text;
}

void PauseMenu::loadSaveState(uint32_t slot) {
    const RuntimeSaveState::Result result = RuntimeSaveState::load(RuntimeSaveState::slotPath(slot));
    saveStateStatus = saveStateResultText(result);
    if (result == RuntimeSaveState::Result::Ok) shouldUnpause = true;
}

void PauseMenu::renameSaveState(uint32_t slot) {
    const std::string hint = TranslationManager::getTranslation("ui.pause.enterSaveStateName");
    const std::string name = Input::openSoftwareKeyboard(hint.c_str());
    if (name.empty()) return;
    saveStateStatus = RuntimeSaveState::renameSlot(slot, name) ? TranslationManager::getTranslation("ui.pause.saveStateRenamed") : TranslationManager::getTranslation("ui.pause.saveStateRenameFailed");
}

void PauseMenu::deleteSaveState(uint32_t slot) {
    if (confirmDeleteSlot != slot) {
        confirmDeleteSlot = slot;
        return;
    }
    saveStateStatus = RuntimeSaveState::deleteSlot(slot) ? TranslationManager::getTranslation("ui.pause.saveStateDeleted") : TranslationManager::getTranslation("ui.pause.saveStateDeleteFailed");
    confirmDeleteSlot = 0;
}

void PauseMenu::build(UI::Builder &b) {
    const Replay::Status::Mode mode = Replay::status().mode;
    const bool replay = mode == Replay::Status::Mode::Replaying;
    const Replay::Status status = Replay::status();
    const bool recording = mode == Replay::Status::Mode::Recording;
    if ((replay || recording) && showingSaveStates) {
        showingSaveStates = false;
        confirmDeleteSlot = 0;
    }
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childDirection = UI::ChildDir::LeftRight,
                  .color = UI::Theme::palette.scrim,
              },
              [&] {
                  b.element({.flags = UI::Flag::ScrollY, .w = UI::Size::fixed(SIDEBAR_WIDTH), .h = UI::Size::grow(), .id = SIDEBAR_SCROLL_ID}, [&] {
                      b.element({
                                    .w = UI::Size::fixed(SIDEBAR_WIDTH),
                                    .h = UI::Size::grow(),
                                    .childDirection = UI::ChildDir::UpDown,
                                    .childGap = 15,
                                    .padding = {10, 10, 15, 0},
                                    .hAlign = UI::Align::Center,
                                    .color = UI::Theme::palette.pagePanel,
                                },
                                [&] {
                                    if (showingSaveStates) {
                                        b.text({.translation = confirmDeleteSlot == 0 ? "ui.pause.saveStatesTitle" : "ui.pause.deleteSaveStateConfirmTitle", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                    } else {
                                        b.text({.translation = "ui.menu.paused", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                        if (recording) b.text({.translation = "ui.pause.recording", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textRecording, .hAlign = UI::Align::Center});
                                        if (replay) b.text({.translation = "ui.pause.replaying", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textReplaying, .hAlign = UI::Align::Center});
                                    }

                                    b.element({
                                                  .flags = UI::Flag::ScrollY,
                                                  .w = UI::Size::grow(),
                                                  .h = UI::Size::grow(),
                                                  .childDirection = UI::ChildDir::UpDown,
                                                  .childGap = 15,
                                                  .id = 0xF031,
                                              },
                                              [&] {
                                                  if (showingSaveStates) {
                                                      if (confirmDeleteSlot != 0) {
                                                          button(b, "ui.action.cancel", [this] { confirmDeleteSlot = 0; }, true);
                                                          button(b, "ui.pause.deleteSaveState", [this] { deleteSaveState(confirmDeleteSlot); }, true);
                                                      } else {
                                                          button(b, "ui.pause.backToPause", [this] { showingSaveStates = false; }, true);
                                                          button(b, "ui.pause.saveCurrentState", [this] {
                                                              const uint32_t target = RuntimeSaveState::nextAvailableSlot();
                                                              if (target == 0) {
                                                                  saveStateStatus = TranslationManager::getTranslation("ui.pause.saveStateSlotsFull");
                                                                  return;
                                                              }

                                                              const RuntimeSaveState::Result result =
                                                                  RuntimeSaveState::save(RuntimeSaveState::slotPath(target));
                                                              saveStateStatus = result == RuntimeSaveState::Result::Ok
                                                                                    ? ""
                                                                                    : saveStateResultText(result); }, true);
                                                          const auto slots = RuntimeSaveState::listSlots();
                                                          if (slots.empty()) {
                                                              b.text({.translation = "ui.pause.noSaveStates",
                                                                      .fontId = 1,
                                                                      .scale = 0.8,
                                                                      .color = {210, 210, 210, 255},
                                                                      .hAlign = UI::Align::Start});
                                                          }

                                                          for (const RuntimeSaveState::Metadata &slot : slots) {
                                                              b.element({.w = UI::Size::grow(),
                                                                         .h = UI::Size::fit(),
                                                                         .childDirection = UI::ChildDir::UpDown,
                                                                         .childGap = 4,
                                                                         .padding = UI::Padding::all(5),
                                                                         .color = {0, 0, 0, 60}},
                                                                        [&] {
                                                                            b.element({.flags = UI::Flag::Focusable,
                                                                                       .w = UI::Size::grow(),
                                                                                       .h = UI::Size::fit(),
                                                                                       .childDirection = UI::ChildDir::LeftRight,
                                                                                       .childGap = 7,
                                                                                       .padding = UI::Padding::all(4),
                                                                                       .vAlign = UI::Align::Center,
                                                                                       .style = UI::StyleId::Button,
                                                                                       .onClick = [this, slot] {
                                                                                           if (slot.contentMatches) {
                                                                                               loadSaveState(slot.slot);
                                                                                           } else {
                                                                                               saveStateStatus = TranslationManager::getTranslation(
                                                                                                   slot.contentHashKnown
                                                                                                       ? "ui.pause.saveStateVersionMismatch"
                                                                                                       : "ui.pause.saveStateUnverified");
                                                                                           }
                                                                                       }},
                                                                                      [&] {
                                                                                          if (FileSystem::fileExists(slot.thumbnailPath)) {
                                                                                              b.element({.w = UI::Size::fixed(88),
                                                                                                         .h = UI::Size::fixed(50)},
                                                                                                        [&] {
                                                                                                            b.image({.imagePath = externalImagePath(slot.thumbnailPath),
                                                                                                                     .fitSize = 88,
                                                                                                                     .fitBox = true});
                                                                                                        });
                                                                                          }
                                                                                          b.element({.w = UI::Size::grow(),
                                                                                                     .h = UI::Size::fit(),
                                                                                                     .childDirection = UI::ChildDir::UpDown,
                                                                                                     .childGap = 2},
                                                                                                    [&] {
                                                                                                        const std::string title = slot.displayName.empty()
                                                                                                                                      ? TranslationManager::getTranslation("ui.pause.slot") +
                                                                                                                                            " " + std::to_string(slot.slot)
                                                                                                                                      : slot.displayName;
                                                                                                        b.text({.text = title,
                                                                                                                .color = {255, 255, 255, 255}});
                                                                                                        b.text({.text = saveSlotTimestamp(slot.timestamp),
                                                                                                                .fontId = 1,
                                                                                                                .scale = 0.7,
                                                                                                                .color = {220, 220, 220, 255}});
                                                                                                        if (!slot.contentMatches) {
                                                                                                            b.text({.translation = slot.contentHashKnown
                                                                                                                                       ? "ui.pause.saveStateVersionMismatch"
                                                                                                                                       : "ui.pause.saveStateUnverified",
                                                                                                                    .fontId = 1,
                                                                                                                    .scale = 0.65,
                                                                                                                    .color = {255, 190, 130, 255}});
                                                                                                        }
                                                                                                    });
                                                                                      });
                                                                            b.element({.w = UI::Size::grow(),
                                                                                       .h = UI::Size::fit(),
                                                                                       .childDirection = UI::ChildDir::LeftRight,
                                                                                       .childGap = 6},
                                                                                      [&] {
                                                                                          button(b, "ui.pause.renameSaveState", [this, slot] { renameSaveState(slot.slot); }, true);
                                                                                          button(b, "ui.pause.deleteSaveState", [this, slot] { deleteSaveState(slot.slot); }, true);
                                                                                      });
                                                                        });
                                                          }
                                                          if (!saveStateStatus.empty()) {
                                                              b.text({.text = saveStateStatus,
                                                                      .fontId = 1,
                                                                      .scale = 0.75,
                                                                      .color = {255, 220, 150, 255},
                                                                      .hAlign = UI::Align::Start});
                                                          }
                                                      }
                                                  } else {
                                                      button(b, "ui.pause.unpause", [this] { shouldUnpause = true; }, true);
                                                      if (replay) replayControls(b, status);
                                                      if (!replay) {
                                                          button(b, "ui.pause.flag", [this] {
                                                              Replay::recordControl("greenFlag");
                                                              BlockExecutor::tickFrameClock();
                                                              Scratch::greenFlagClicked();
                                                              shouldUnpause = true; }, true);
                                                          button(b, "ui.pause.stop", [this] {
                                                              Replay::recordControl("stop");
                                                              Scratch::stopClicked();
                                                              shouldUnpause = true; }, true);
                                                          pauseToggle(b, "ui.pause.turbo", Scratch::turbo);
                                                          if (!recording) {
                                                              button(b, "ui.pause.saveStates", [this] {
                                                                  showingSaveStates = true;
                                                                  confirmDeleteSlot = 0; }, true);
                                                          }
                                                      }
                                                      button(b, replay ? "ui.pause.exitReplay" : "ui.pause.exit", [this] {
                                                          Scratch::shouldStop = true;
                                                          shouldUnpause = true; }, true);
#if !defined(__3DS__) && !defined(__PSP__) && !defined(VITA) && !defined(__SWITCH__) && !defined(__WIIU__)
                                                      button(b, "ui.menu.exit", [this] {
                                                              OS::toExit = true;
                                                              shouldUnpause = true; }, true);
#endif
                                                  }
                                              });
                                });
                  });
                  b.element({.w = UI::Size::grow(), .h = UI::Size::grow(), .childDirection = UI::ChildDir::UpDown}, [&] {
                      IngameMenu::overlay(b);
                  });
              });
}
