#include <algorithm>
#include <array>
#include <cstdio>
#include <overlay.hpp>
#include <runtime.hpp>
#include <timer.hpp>

namespace Overlay {

namespace {

std::array<Placement, MODULE_COUNT> placements = {{
    {Mode::Always, Side::Left},    // Recording
    {Mode::Always, Side::Left},    // Replay
    {Mode::DebugOnly, Side::Left}, // FPS
    {Mode::DebugOnly, Side::Left}, // ScriptTime
    {Mode::DebugOnly, Side::Left}, // FrameTime
}};

Stats shown;
Timer frameClock(false, true);
Timer scriptClock(false, true);
Timer renderClock(false, true);
bool haveFrame = false;
double scriptAccumMs = 0;

bool timingNeeded() {
    return visible(Module::FPS) || visible(Module::ScriptTime) || visible(Module::FrameTime);
}

} // namespace

Placement &placement(Module module) { return placements[static_cast<size_t>(module)]; }

bool visible(Module module) {
    switch (placement(module).mode) {
    case Mode::Always:
        return true;
    case Mode::DebugOnly:
        return Scratch::debugVars;
    default:
        return false;
    }
}

const Stats &stats() { return shown; }

void beginFrame(bool isShown) {
    if (!timingNeeded()) {
        haveFrame = false;
        scriptAccumMs = 0;
        return;
    }
    if (isShown) {
        if (haveFrame) {
            const double dt = frameClock.getTimeMsDouble();
            if (dt > 0) shown.fps = 1000.0 / dt;
        }
        frameClock.start();
        haveFrame = true;
    }
    scriptClock.start();
}

void endScripts() {
    if (haveFrame) scriptAccumMs += scriptClock.getTimeMsDouble();
    scriptClock.start();
}

void beginRender() {
    if (haveFrame) renderClock.start();
}

void endRender() {
    if (!haveFrame) return;
    shown.renderMs = renderClock.getTimeMsDouble();
    shown.scriptMs = scriptAccumMs;
    shown.frameMs = scriptAccumMs + shown.renderMs;
    scriptAccumMs = 0;
}

std::string formatMs(double ms) {
    const int hundredths = static_cast<int>(std::max(0.0, ms) * 100.0 + 0.5);
    char text[24];
    std::snprintf(text, sizeof(text), "%d.%02d ms", hundredths / 100, hundredths % 100);
    return text;
}

} // namespace Overlay
