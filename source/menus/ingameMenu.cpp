#include "ingameMenu.hpp"
#include "input.hpp"
#include "keyboard.hpp"
#include "menuManager.hpp"
#include "theme.hpp"
#include "types.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <log.hpp>
#include <memory_monitor.hpp>
#include <overlay.hpp>
#include <replay.hpp>
#include <runtime.hpp>
#include <runtime/bytecode_executor.hpp>
#include <translation.hpp>

namespace {

constexpr UI::Color kWhite{255, 255, 255, 255};
constexpr UI::Color kBlack{0, 0, 0, 255};

uint8_t px(float v) { return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v)), 0, 255)); }
int16_t pos(float v) { return static_cast<int16_t>(std::lround(v)); }
UI::Size fixedPx(float v) { return UI::Size::fixed(static_cast<uint16_t>(std::max(0.0f, std::round(v)))); }
uint16_t scrollId(const std::string &id) { return 0x8000 | (std::hash<std::string>{}(id) & 0x7FFF); }

template <class C>
UI::Color toColor(const C &c) {
    return {static_cast<uint8_t>(c.r), static_cast<uint8_t>(c.g), static_cast<uint8_t>(c.b), 255};
}

void labelBold(UI::Builder &b, const std::string &s, float fontScale, UI::Color color,
               UI::Align hAlign = UI::Align::Start) {
    b.text({.text = s, .fontId = 0, .scale = fontScale, .color = color, .hAlign = hAlign});
}

void label(UI::Builder &b, const std::string &s, float fontScale, UI::Color color,
           UI::Align hAlign = UI::Align::Start) {
    b.text({.text = s, .fontId = 0, .scale = fontScale, .color = color, .hAlign = hAlign});
}

void minWidth(UI::Builder &b, float w) {
    b.element({.w = fixedPx(w), .h = UI::Size::fixed(0)});
}

void valuePill(UI::Builder &b, float scale, UI::Color bg, const std::string &value, float fontScale, float padX, float minW) {
    b.element({
                  .padding = UI::Padding::axis(px(padX), 0),
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
                  .color = bg,
                  .style = UI::StyleId::MonitorValue,
              },
              [&] {
                  minWidth(b, minW);
                  label(b, value, fontScale, kWhite);
              });
}

struct Inner {
    UI::ChildDir dir = UI::ChildDir::UpDown;
    uint8_t gap = 0;
    UI::Padding pad = {};
    UI::Align hAlign = UI::Align::Start;
    UI::Color tint = {};
    uint8_t flags = 0;
    UI::Align vAlign = UI::Align::Start;
};

template <class F>
void panel(UI::Builder &b, float scale, uint8_t style, float x, float y, UI::Size w, UI::Size h,
           const Inner &in, F &&body) {
    b.element({
                  .flags = static_cast<uint8_t>(UI::Flag::Floating | in.flags),
                  .w = w,
                  .h = h,
                  .x = pos(x),
                  .y = pos(y),
                  .childDirection = in.dir,
                  .childGap = in.gap,
                  .padding = in.pad,
                  .hAlign = in.hAlign,
                  .vAlign = in.vAlign,
                  .color = in.tint,
                  .style = style,
              },
              body);
}

float gutterWidth(size_t count, float fontScale, float scale) {
    auto probe = createTextObject(std::to_string(count), 0, 0, UI::Theme::fonts[0]);
    probe->setScale(fontScale);
    return std::max(20.0f * scale, probe->getSize()[0] + 10.0f * scale);
}

uint16_t sliderId(const std::string &id) { return 0x4000 | (std::hash<std::string>{}(id) & 0x3FFF); }

void setSliderValue(const std::string &monitorId, double t) {
    const auto it = Render::monitors.find(monitorId);
    if (it == Render::monitors.end()) return;
    auto &var = it->second;

    double v = var.sliderMin + t * (var.sliderMax - var.sliderMin);
    if (var.isDiscrete) v = static_cast<int>(v);
    else v = std::round(v * 100.0) / 100.0;

    var.value = Value(v);
    if (var.opcode == "data_variable") {
        for (auto &spr : Scratch::sprites)
            if (spr->variables.find(var.id) != spr->variables.end())
                BlockExecutor::setVariableValue(var.id, Value(v), spr);
    }
}

void pageButton(UI::Builder &b, float scale, const char *glyph, bool enabled, std::function<void()> onClick) {
    const UI::Size size = fixedPx(12 * scale);
    if (!enabled) {
        b.element({.w = size, .h = size});
        return;
    }
    b.element({.flags = UI::Flag::Focusable,
               .w = size,
               .h = size,
               .hAlign = UI::Align::Center,
               .vAlign = UI::Align::Center,
               .style = UI::StyleId::PageButton,
               .onClick = std::move(onClick)},
              [&] {
                  labelBold(b, glyph, scale / 2.0f, kBlack, UI::Align::Center);
              });
}

} // namespace

bool IngameMenu::hasLiveContent() {
    for (const auto &[id, var] : Render::monitors)
        if (var.visible) return true;
    if (Input::isTextInputActive() || Keyboard::isOpen()) return true;
    const bool replayIdle = Replay::status().mode == Replay::Status::Mode::Idle;
    for (const Overlay::Module module : Overlay::order()) {
        if (!Overlay::visible(module)) continue;
        if ((module == Overlay::Module::Recording || module == Overlay::Module::Replay) && replayIdle) continue;
        return true;
    }
    return false;
}

IngameMenu::IngameMenu() {
    MenuManager::canChangeTabs = false;
}

IngameMenu::~IngameMenu() {
}

void IngameMenu::variableNormal(UI::Builder &b, Monitor &var, float x, float y) {
    const float font = scale / 2.0f;
    const auto valueColor = toColor(Render::getMonitorValueColor(var.opcode));
    x += scale;
    y += scale;

    panel(b, scale, UI::StyleId::MonitorPanel, x, y, UI::Size::fit(), UI::Size::fit(),
          Inner{UI::ChildDir::LeftRight, px(4 * scale), UI::Padding::axis(px(4 * scale), px(2 * scale)), UI::Align::Center, {}, 0, UI::Align::Center},
          [&] {
              labelBold(b, var.displayName, font, kBlack);
              valuePill(b, scale, valueColor, Render::getVariableValueString(var.value), font, 4 * scale, 32 * scale);
          });
}

void IngameMenu::variableBig(UI::Builder &b, Monitor &var, float x, float y) {
    const float font = scale / 2.0f;
    const auto valueColor = toColor(Render::getMonitorValueColor(var.opcode));
    x += scale;
    y += scale;

    panel(b, scale, UI::StyleId::MonitorLarge, x, y, UI::Size::fit(), UI::Size::fit(),
          Inner{UI::ChildDir::UpDown, 0, UI::Padding::axis(px(2 * scale), 0), UI::Align::Center, valueColor, 0, UI::Align::Center},
          [&] {
              minWidth(b, 36 * scale);
              label(b, Render::getVariableValueString(var.value), 1.25f * font, kWhite);
          });
}

void IngameMenu::variableSlider(UI::Builder &b, Monitor &var, float x, float y) {
    const float font = scale / 2.0f;
    const auto valueColor = toColor(Render::getMonitorValueColor(var.opcode));
    x += scale;
    y += scale;

    const double lo = var.sliderMin, hi = var.sliderMax;
    const double value = var.value.get<double>();
    const double n = hi > lo ? std::clamp((value - lo) / (hi - lo), 0.0, 1.0) : 0.0;
    const int before = std::clamp(static_cast<int>(std::lround(n * 1000.0)), 1, 999);

    panel(b, scale, UI::StyleId::MonitorPanel, x, y, UI::Size::fit(), UI::Size::fit(),
          Inner{UI::ChildDir::UpDown, px(4 * scale), UI::Padding::axis(px(4 * scale), px(2 * scale)), UI::Align::Start},
          [&] {
              b.element({.childDirection = UI::ChildDir::LeftRight, .childGap = px(4 * scale), .hAlign = UI::Align::Center, .vAlign = UI::Align::Center}, [&] {
                  labelBold(b, var.displayName, font, kBlack);
                  valuePill(b, scale, valueColor, Render::getVariableValueString(var.value), font, 4 * scale, 32 * scale);
              });

              const float handleW = 13 * scale;
              const float handlePx = std::round(handleW) * b.scale;

              b.element({.w = UI::Size::grow(),
                         .padding = UI::Padding::axis(0, px(8 * scale)),
                         .id = sliderId(var.id),
                         .onDrag = [monitorId = var.id, handlePx](const UI::DragPoint &p) {
                             const float travel = std::max(1.0f, p.w - handlePx);
                             const double t = std::clamp((p.x - handlePx / 2.0f) / travel, 0.0f, 1.0f);
                             setSliderValue(monitorId, t);
                         }},
                        [&] {
                            b.element({
                                          .w = UI::Size::grow(),
                                          .h = fixedPx(7 * scale),
                                          .childDirection = UI::ChildDir::LeftRight,
                                          .hAlign = UI::Align::Center,
                                          .vAlign = UI::Align::Center,
                                          .style = UI::StyleId::MonitorSliderTrack,
                                      },
                                      [&] {
                                          b.element({.w = UI::Size::make(UI::SizeMode::Grow, before)});
                                          b.element({
                                              .w = fixedPx(13 * scale),
                                              .h = fixedPx(13 * scale),
                                              .style = UI::StyleId::MonitorSliderHandle,
                                          });
                                          b.element({.w = UI::Size::make(UI::SizeMode::Grow, 1000 - before)});
                                      });
                        });
          });
}

void IngameMenu::listVariable(UI::Builder &b, const Value &item, size_t index, float gutterW) {
    const float font = scale / 2.0f;
    const std::string value = Render::getListValueString(item);

    b.element({.w = UI::Size::grow(),
               .childDirection = UI::ChildDir::LeftRight,
               .hAlign = UI::Align::Center,
               .vAlign = UI::Align::Center},
              [&] {
                  b.element({.w = fixedPx(gutterW), .hAlign = UI::Align::Center, .vAlign = UI::Align::Center}, [&] {
                      labelBold(b, std::to_string(index + 1), font, kBlack);
                  });

                  b.element({.flags = UI::Flag::Focusable,
                             .w = UI::Size::grow(),
                             .padding = UI::Padding::axis(px(4 * scale), px(2 * scale)),
                             .style = UI::StyleId::MonitorListItem,
                             .onClick = [value] {
                                 Input::setClipboardText(value);
                             }},
                            [&] {
                                label(b, value, font, kWhite);
                            });
              });
}

void IngameMenu::list(UI::Builder &b, Monitor &var, float x, float y) {
    const size_t maxListRows = 50;
    const float font = scale / 2.0f;
    const float w = var.width * scale;
    const float h = var.height * scale;
    const uint8_t gap = px(3 * scale);
    const float gutter = gutterWidth(var.list.size(), font, scale);

    const size_t pages = std::max<size_t>(1, (var.list.size() + maxListRows - 1) / maxListRows);
    size_t &page = listPages[var.id];
    page = std::min(page, pages - 1);
    const size_t first = page * maxListRows;
    const size_t last = std::min(var.list.size(), first + maxListRows);

    auto changePage = [this, &b, id = var.id](int delta) {
        size_t &p = listPages[id];
        p = delta < 0 ? (p > 0 ? p - 1 : 0) : p + 1;
        if (UI::ScrollState *s = MenuManager::elements->findOrCreateScroll(scrollId(id))) s->y = 0;
        b.dirty = true;
    };

    panel(b, scale, UI::StyleId::MonitorPanel, x, y, fixedPx(w), fixedPx(h), Inner{.flags = UI::Flag::ScrollHost}, [&] {
        b.element({
                      .w = UI::Size::grow(),
                      .padding = UI::Padding::axis(0, px(2 * scale)),
                      .hAlign = UI::Align::Center,
                      .vAlign = UI::Align::Center,
                      .style = UI::StyleId::MonitorListBar,
                  },
                  [&] {
                      labelBold(b, var.displayName, font, kBlack, UI::Align::Center);
                  });

        b.element({.flags = UI::Flag::ScrollY,
                   .w = UI::Size::grow(),
                   .h = UI::Size::grow(),
                   .childGap = gap,
                   .padding = {0, px(4 * scale), gap, gap},
                   .id = scrollId(var.id)},
                  [&] {
                      if (var.list.empty()) {
                          labelBold(b, "(empty)", font, kBlack, UI::Align::Center);
                          return;
                      }
                      for (size_t i = first; i < last; ++i)
                          listVariable(b, var.list[i], i, gutter);
                  });

        b.element({
                      .w = UI::Size::grow(),
                      .childDirection = UI::ChildDir::LeftRight,
                      .childGap = px(2 * scale),
                      .padding = UI::Padding::axis(px(2 * scale), px(2 * scale)),
                      .hAlign = UI::Align::Center,
                      .vAlign = UI::Align::Center,
                      .style = UI::StyleId::MonitorListBar,
                  },
                  [&] {
                      if (pages > 1) pageButton(b, scale, "<", page > 0, [changePage] { changePage(-1); });

                      std::string text = "length " + std::to_string(var.list.size());
                      if (pages > 1) text += " (" + std::to_string(page + 1) + " / " + std::to_string(pages) + ")";
                      b.element({.w = UI::Size::grow(), .hAlign = UI::Align::Center, .vAlign = UI::Align::Center}, [&] {
                          labelBold(b, text, font, kBlack, UI::Align::Center);
                      });

                      if (pages > 1) pageButton(b, scale, ">", page + 1 < pages, [changePage] { changePage(1); });
                  });
    });
}

void IngameMenu::askMenu(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .padding = UI::Padding::all(10),
              },
              [&] {
                  b.element({
                                .w = UI::Size::grow(),
                                .h = UI::Size::fit(),
                                .childDirection = UI::ChildDir::LeftRight,
                                .childGap = 5,
                                .padding = UI::Padding::all(15),
                                .hAlign = UI::Align::Center,
                                .vAlign = UI::Align::Center,
                                .style = UI::StyleId::AskBox,
                            },
                            [&] {
                                b.textField({
                                    .value = &Input::inputText,
                                    .edit = &askEdit,
                                    .id = 3,
                                    .padding = UI::Padding::axis(8, 4),
                                    .style = UI::StyleId::AskTextInput,
                                    .fontId = 0,
                                    .scale = 0.75,
                                    .textColor = {0, 0, 0, 255},
                                    .selectionColor = {170, 205, 255, 255},
                                    .caretColor = {0, 0, 0, 255},
                                    .external = true,
                                });

                                b.element({.flags = UI::Flag::Focusable,
                                           .w = UI::Size::fixed(32),
                                           .h = UI::Size::fixed(32),
                                           .style = UI::StyleId::AskConfirm,
                                           .onClick = [&] {
                                               Input::endTextInput();
                                           }

                                          },
                                          [&] {
                                              b.text({.text = "=", .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                                          });
                            });
              });
}

static std::string clockText(double seconds) {
    const int total = static_cast<int>(seconds);
    char text[16];
    std::snprintf(text, sizeof(text), "%d:%02d", total / 60, total % 60);
    return text;
}

namespace {

constexpr UI::Color kOverlayBackground{0, 0, 0, 150};

UI::Align overlayAlign = UI::Align::Start;

void overlayPanel(UI::Builder &b, const std::function<void()> &content) {
    b.element({
                  .w = UI::Size::fit(),
                  .h = UI::Size::fit(),
                  .childDirection = UI::ChildDir::UpDown,
                  .childGap = 4,
                  .padding = UI::Padding::axis(8, 5),
                  .hAlign = overlayAlign,
                  .color = kOverlayBackground,
              },
              content);
}

void overlayText(UI::Builder &b, const std::string &text, float scale = 0.8f, UI::Color color = kWhite) {
    b.text({.text = text, .fontId = 0, .scale = scale, .color = color});
}

void overlayLine(UI::Builder &b, const std::string &name, const std::string &value) {
    overlayPanel(b, [&] { overlayText(b, name + " " + value); });
}

} // namespace

void IngameMenu::overlayModule(UI::Builder &b, Overlay::Module module) {
    using Overlay::Module;
    const Overlay::Stats &stats = Overlay::stats();

    switch (module) {
    case Module::Recording:
    case Module::Replay: {
        const Replay::Status status = Replay::status();
        const bool recording = status.mode == Replay::Status::Mode::Recording;
        if (status.mode == Replay::Status::Mode::Idle || recording != (module == Module::Recording)) return;
        constexpr uint16_t barWidth = 110;
        overlayPanel(b, [&] {
            b.element({
                          .w = UI::Size::fit(),
                          .h = UI::Size::fit(),
                          .childDirection = UI::ChildDir::LeftRight,
                          .childGap = 6,
                          .vAlign = UI::Align::Center,
                      },
                      [&] {
                          if (recording) b.element({.w = UI::Size::fixed(10), .h = UI::Size::fixed(10), .color = {230, 50, 50, 255}});
                          overlayText(b, recording ? "REC " + clockText(status.seconds)
                                                   : clockText(status.seconds) + " / " + clockText(status.totalSeconds));
                      });
            if (!recording && status.divergedAt >= 0)
                overlayText(b, TranslationManager::getTranslation("ui.replay.diverged") + " " + std::to_string(status.divergedAt), 0.7f, {255, 190, 90, 255});
            if (!recording && status.totalFrames > 0) {
                const float progress = std::clamp(static_cast<float>(status.frame) / status.totalFrames, 0.0f, 1.0f);
                b.element({.w = UI::Size::fixed(barWidth), .h = UI::Size::fixed(4), .color = {255, 255, 255, 70}}, [&] {
                    b.element({.w = UI::Size::fixed(static_cast<uint16_t>(barWidth * progress)), .h = UI::Size::grow(), .color = {110, 220, 130, 255}});
                });
            }
        });
        break;
    }
    case Module::FPS: {
        const auto shownFps = [](double fps) {
            if (Scratch::FPS > 0 && !Scratch::turbo) fps = std::min(fps, static_cast<double>(Scratch::FPS));
            return std::to_string(static_cast<int>(fps + 0.5));
        };
        overlayPanel(b, [&] {
            overlayText(b, TranslationManager::getTranslation("ui.overlay.fps") + " " + shownFps(stats.fps));
            if (Overlay::options().fpsAdvanced)
                overlayText(b, TranslationManager::getTranslation("ui.overlay.fps.average") + " " + shownFps(stats.fpsAverage) + "  " + TranslationManager::getTranslation("ui.overlay.fps.low") + " " + shownFps(stats.fpsLow) + "  " + TranslationManager::getTranslation("ui.overlay.fps.high") + " " + shownFps(stats.fpsHigh),
                            0.65f, {220, 220, 220, 255});
        });
        break;
    }
    case Module::Memory: {
        const Overlay::Memory &memory = Overlay::memory();
        if (!memory.valid) return;
        constexpr uint16_t barWidth = 140;

        const auto drawBar = [&](const MemoryMonitor::Breakdown &breakdown) {
            if (breakdown.total == 0) return;
            b.element({.w = UI::Size::fixed(barWidth), .h = UI::Size::fixed(6), .childDirection = UI::ChildDir::LeftRight, .childGap = 1}, [&] {
                for (size_t i = 0; i < breakdown.count; i++) {
                    const MemoryMonitor::Segment &segment = breakdown.segments[i];
                    if (segment.bytes == 0) continue;
                    const size_t weight = std::clamp<size_t>(segment.bytes * 1000 / breakdown.total, 1, 1000);
                    const MemoryMonitor::Rgb rgb = MemoryMonitor::categoryColor(segment.category);
                    const UI::Color color{rgb.r, rgb.g, rgb.b, 255};
                    b.element({.w = UI::Size::make(UI::SizeMode::Grow, static_cast<uint16_t>(weight)), .h = UI::Size::grow(), .color = color});
                }
            });
        };

        overlayPanel(b, [&] {
            std::string text = TranslationManager::getTranslation("ui.overlay.memory") + " " + MemoryMonitor::formatBytes(memory.processBytes);
            if (memory.availableBytes > 0) text += " (" + MemoryMonitor::formatBytes(memory.availableBytes) + " " + TranslationManager::getTranslation("ui.overlay.memory.free") + ")";
            overlayText(b, text);
            if (Overlay::options().memoryBar) drawBar(memory.breakdown);

            const OS::MemoryStats &stats = MemoryMonitor::lastStats();
            if (stats.secondaryTotal > 0) {
                const size_t free = std::min(stats.secondaryAvailable, stats.secondaryTotal);
                const size_t used = stats.secondaryTotal - free;
                const std::string name = stats.secondaryName ? stats.secondaryName : "Secondary";
                overlayText(b, name + " " + MemoryMonitor::formatBytes(used) + " (" + MemoryMonitor::formatBytes(free) + " " +
                                   TranslationManager::getTranslation("ui.overlay.memory.free") + ")");
                if (Overlay::options().memoryBar) drawBar(MemoryMonitor::breakdownSecondary(stats));
            }
        });
        break;
    }
    case Module::ScriptTime:
        overlayLine(b, TranslationManager::getTranslation("ui.overlay.script"), Overlay::formatMs(stats.scriptMs));
        break;
    case Module::FrameTime:
        overlayLine(b, TranslationManager::getTranslation("ui.overlay.frame"),
                    Overlay::formatMs(stats.frameMs) + " (" + TranslationManager::getTranslation("ui.overlay.render") + " " + Overlay::formatMs(stats.renderMs) + ")");
        break;
    case Module::Sprites:
        overlayLine(b, TranslationManager::getTranslation("ui.overlay.sprites"),
                    std::to_string(Scratch::sprites.size() - Scratch::cloneCount) + "  " + TranslationManager::getTranslation("ui.overlay.clones") + " " +
                        std::to_string(Scratch::cloneCount) + "/" + std::to_string(Scratch::maxClones));
        break;
    case Module::Runtime: {
        const char *backend = !Scratch::useBytecode ? "Interpreter" : Scratch::useJit ? "JIT"
                                                                                      : "Bytecode";
        overlayLine(b, TranslationManager::getTranslation("ui.overlay.runtime"),
                    std::string(backend) + "  " + TranslationManager::getTranslation("ui.overlay.threads") + " " +
                        std::to_string(BlockExecutor::threads.size() + BytecodeExecutor::threads.size()));
        break;
    }
    case Module::Passes:
        overlayLine(b, TranslationManager::getTranslation("ui.overlay.passes"), std::to_string(stats.passes));
        break;
    case Module::Turbo:
        if (Scratch::turbo) overlayText(b, TranslationManager::getTranslation("ui.overlay.turbo"));
        break;
    default:
        break;
    }
}

namespace {
constexpr uint16_t LEFT_ID = 0xE1A0, RIGHT_ID = 0xE1A1;
constexpr float PADDING = 8, GAP = 12;
bool merged = false;
float neededWidth = 0;
float overlayScale = 1.0f;
} // namespace

void IngameMenu::measureOverlay(UI::Builder &b) {
    if (!MenuManager::elements || overlayScale <= 0) return;
    float left = -1, right = -1;
    for (uint16_t i = 0; i < MenuManager::elements->count; i++) {
        const UI::Element &e = MenuManager::elements->elements[i];
        if (e.id == LEFT_ID) left = e.rect.w;
        else if (e.id == RIGHT_ID) right = e.rect.w;
    }
    if (!merged && left >= 0 && right >= 0) neededWidth = (left + right) / overlayScale + GAP;
    if (neededWidth <= 0) return;
    const float available = Render::getWidth() / overlayScale - PADDING * 2;
    const bool shouldMerge = merged ? neededWidth > available - 24 : neededWidth > available;
    if (shouldMerge != merged) {
        merged = shouldMerge;
        b.dirty = true;
    }
}

void IngameMenu::overlay(UI::Builder &b) {
    // custom scaling logic
    const float savedScale = b.scale;
    const float menuScale = UI::Scaling::forViewport(Render::getWidth(), Render::getHeight());
    const float density = Render::getPixelDensity() > 0.0f ? Render::getPixelDensity() : 1.0f;
    b.scale = menuScale > density ? menuScale
                                  : std::clamp(std::min(Render::getWidth() / (900.0f * density), Render::getHeight() / (600.0f * density)), 0.5f, 1.0f) * density;

    overlayScale = b.scale;

    const auto column = [&](uint16_t id, Overlay::Side side, bool all) {
        const UI::Align align = side == Overlay::Side::Right && !all ? UI::Align::End : UI::Align::Start;
        b.element({
                      .w = UI::Size::fit(),
                      .h = UI::Size::fit(),
                      .childDirection = UI::ChildDir::UpDown,
                      .childGap = 4,
                      .hAlign = align,
                      .id = id,
                  },
                  [&] {
                      overlayAlign = align;
                      for (const Overlay::Module module : Overlay::order()) {
                          if (!all && Overlay::placement(module).side != side) continue;
                          if (!Overlay::visible(module)) continue;
                          overlayModule(b, module);
                      }
                  });
    };

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::fit(),
                  .childDirection = UI::ChildDir::LeftRight,
                  .padding = UI::Padding::all(8),
              },
              [&] {
                  if (merged) {
                      column(LEFT_ID, Overlay::Side::Left, true);
                      return;
                  }
                  column(LEFT_ID, Overlay::Side::Left, false);
                  b.element({.w = UI::Size::grow(), .h = UI::Size::fixed(1)});
                  column(RIGHT_ID, Overlay::Side::Right, false);
              });
    b.scale = savedScale;
}

void IngameMenu::build(UI::Builder &b) {
    scale = Render::renderScale;

    const float menuScale = b.scale;
    b.scale = b.ingameScale;

    const float screenW = Render::getWidth();
    const float screenH = Render::getHeight();

    const float screenAspect = screenW / screenH;
    const float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;
    float barX = 0.0f, barY = 0.0f;
    if (screenAspect > projectAspect) barX = (screenW - Scratch::projectWidth * scale) / 2.0f;
    else if (screenAspect < projectAspect) barY = (screenH - Scratch::projectHeight * scale) / 2.0f;

    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childDirection = UI::ChildDir::UpDown,
              },
              [&] {
                  overlay(b);

                  b.element({
                      .w = UI::Size::grow(),
                      .h = UI::Size::grow(),
                  });

                  for (auto &[id, var] : Render::monitors) {
                      if (!var.visible) continue;

                      // Turbowarp's monitor position math
                      const float projectX = (var.x + offsetX) + (Scratch::projectWidth - 480) * 0.5f;
                      const float projectY = (var.y + offsetY) + (Scratch::projectHeight - 360) * 0.5f;
                      const float x = projectX * scale + barX;
                      const float y = projectY * scale + barY;

                      if (var.mode == "list") list(b, var, x + 4 * scale, y + 2 * scale);
                      else if (var.mode == "large") variableBig(b, var, x, y);
                      else if (var.mode == "slider") variableSlider(b, var, x, y);
                      else variableNormal(b, var, x, y);
                  }

                  if (Input::isTextInputActive()) {
                      b.scale = menuScale;
                      b.keyboardNav = true;
                      askMenu(b);
                  } else {
                      b.keyboardNav = false;
                  }
              });
}
