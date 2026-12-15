#include "pauseMenu.hpp"
#include "ingameMenu.hpp"
#include "menuManager.hpp"
#include "translation.hpp"
#include <algorithm>
#include <audiostack.hpp>
#include <cmath>
#include <replay.hpp>
#include <runtime.hpp>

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

void PauseMenu::build(UI::Builder &b) {
    const Replay::Status::Mode mode = Replay::status().mode;
    const bool replay = mode == Replay::Status::Mode::Replaying;
    const Replay::Status status = Replay::status();
    const bool recording = mode == Replay::Status::Mode::Recording;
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
                                    b.text({.translation = "ui.menu.paused", .scale = 1.15, .color = UI::Theme::palette.text, .hAlign = UI::Align::Center});
                                    if (recording) b.text({.translation = "ui.pause.recording", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textRecording, .hAlign = UI::Align::Center});
                                    if (replay) b.text({.translation = "ui.pause.replaying", .fontId = 1, .scale = 0.8, .color = UI::Theme::palette.textReplaying, .hAlign = UI::Align::Center});

                                    b.element({
                                                  .flags = UI::Flag::ScrollY,
                                                  .w = UI::Size::grow(),
                                                  .h = UI::Size::grow(),
                                                  .childDirection = UI::ChildDir::UpDown,
                                                  .childGap = 15,
                                                  .id = 0xF031,
                                              },
                                              [&] {
                                                  button(
                                                      b, "ui.pause.unpause", [&] { shouldUnpause = true; }, true);
                                                  if (replay) replayControls(b, status);
                                                  if (!replay) {
                                                      button(
                                                          b, "ui.pause.flag", [&] {
                                                              Replay::recordControl("greenFlag");
                                                              Scratch::greenFlagClicked();
                                                              shouldUnpause = true;
                                                          },
                                                          true);
                                                      button(
                                                          b, "ui.pause.stop", [&] {
                                                              Replay::recordControl("stop");
                                                              Scratch::stopClicked();
                                                              shouldUnpause = true;
                                                          },
                                                          true);
                                                      pauseToggle(b, "ui.pause.turbo", Scratch::turbo);
                                                  }
                                                  button(
                                                      b, replay ? "ui.pause.exitReplay" : "ui.pause.exit", [&] {
                                                          Scratch::shouldStop = true;
                                                          shouldUnpause = true;
                                                      },
                                                      true);
                                              });
                                });
                  });
                  b.element({.w = UI::Size::grow(), .h = UI::Size::grow(), .childDirection = UI::ChildDir::UpDown}, [&] {
                      IngameMenu::overlay(b);
                  });
              });
}
