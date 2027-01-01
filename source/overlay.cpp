#include <algorithm>
#include <array>
#include <cstdio>
#include <overlay.hpp>
#include <runtime.hpp>
#include <settings.hpp>
#include <timer.hpp>
#ifdef __XBOX360__
#include <platforms/xbox360/frame_times.hpp>
#endif

namespace Overlay {

namespace {

const std::array<Placement, MODULE_COUNT> defaultPlacements = {{
    {Mode::Always, Side::Left},    // Recording
    {Mode::Always, Side::Left},    // Replay
    {Mode::DebugOnly, Side::Left}, // FPS
    {Mode::DebugOnly, Side::Left}, // Memory
    {Mode::DebugOnly, Side::Left}, // ScriptTime
    {Mode::DebugOnly, Side::Left}, // FrameTime
    {Mode::Never, Side::Left},     // Sprites
    {Mode::Never, Side::Left},     // Runtime
    {Mode::Never, Side::Left},     // Passes
    {Mode::Never, Side::Left},     // Turbo
}};
const std::array<const char *, MODULE_COUNT> keys = {"recording", "replay", "fps", "memory", "script", "frame", "sprites", "runtime", "passes", "turbo"};

std::array<Placement, MODULE_COUNT> placements = defaultPlacements;
std::array<Module, MODULE_COUNT> drawOrder = {Module::Recording, Module::Replay, Module::FPS, Module::Memory, Module::ScriptTime, Module::FrameTime, Module::Sprites, Module::Runtime, Module::Passes, Module::Turbo};

const char *modeKey(Mode mode) { return mode == Mode::Always ? "always" : mode == Mode::DebugOnly ? "debug"
                                                                                                  : "never"; }
Mode modeFromKey(const std::string &key, Mode fallback) {
    if (key == "never") return Mode::Never;
    if (key == "always") return Mode::Always;
    if (key == "debug") return Mode::DebugOnly;
    return fallback;
}

Options currentOptions;
Memory sampled;
Timer memoryClock(false, true);
bool memorySampledOnce = false;
bool countingMemory = false;
// Counting a big project all at once would drop a frame.
constexpr double MEMORY_COUNT_BUDGET_MS = 0.5;

constexpr size_t FPS_SAMPLES = 240;
constexpr double FPS_WINDOW_MS = 2000.0;
struct FpsSample {
    double atMs = 0;
    double fps = 0;
};
std::array<FpsSample, FPS_SAMPLES> fpsRing{};
size_t fpsHead = 0, fpsCount = 0;
Timer fpsWindowClock(true, true);

Stats shown;
Timer frameClock(false, true);
Timer scriptClock(false, true);
Timer renderClock(false, true);
bool haveFrame = false;
double scriptAccumMs = 0;

bool memoryNeeded() { return visible(Module::Memory) && MemoryMonitor::isSupported(); }

bool timingNeeded() {
    return visible(Module::FPS) || visible(Module::ScriptTime) || visible(Module::FrameTime);
}

} // namespace

Placement &placement(Module module) { return placements[static_cast<size_t>(module)]; }
Options &options() { return currentOptions; }
const Memory &memory() { return sampled; }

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

const std::array<Module, MODULE_COUNT> &order() { return drawOrder; }

void moveTo(Module module, size_t position) {
    position = std::min(position, MODULE_COUNT - 1);
    const auto from = std::find(drawOrder.begin(), drawOrder.end(), module);
    const size_t index = static_cast<size_t>(from - drawOrder.begin());
    if (index < position) std::rotate(drawOrder.begin() + index, drawOrder.begin() + index + 1, drawOrder.begin() + position + 1);
    else if (index > position) std::rotate(drawOrder.begin() + position, drawOrder.begin() + index, drawOrder.begin() + index + 1);
}

const char *key(Module module) { return keys[static_cast<size_t>(module)]; }

bool shift(Module module, int direction) {
    const Side side = placement(module).side;
    auto it = std::find(drawOrder.begin(), drawOrder.end(), module);
    for (;;) {
        if (direction < 0) {
            if (it == drawOrder.begin()) return false;
            --it;
        } else {
            if (++it == drawOrder.end()) return false;
        }
        if (placement(*it).side != side) continue;
        moveTo(module, static_cast<size_t>(it - drawOrder.begin()));
        return true;
    }
}

void resetLayout() {
    currentOptions = {};
    placements = defaultPlacements;
    drawOrder = {Module::Recording, Module::Replay, Module::FPS, Module::Memory, Module::ScriptTime, Module::FrameTime, Module::Sprites, Module::Runtime, Module::Passes, Module::Turbo};
}

void load() {
    resetLayout();
    const sejson::Mut config = SettingsManager::getConfigSettings();
    const sejson::Mut saved = config["Overlay"];
    if (!saved.is_object()) return;

    const sejson::Mut savedOptions = saved["options"];
    if (savedOptions.is_object()) {
        if (savedOptions["fpsAdvanced"].is_boolean()) currentOptions.fpsAdvanced = savedOptions["fpsAdvanced"].get<bool>();
        if (savedOptions["memoryBar"].is_boolean()) currentOptions.memoryBar = savedOptions["memoryBar"].get<bool>();
    }

    const sejson::Mut modules = saved["modules"];
    if (modules.is_object()) {
        for (size_t i = 0; i < MODULE_COUNT; i++) {
            const sejson::Mut entry = modules[keys[i]];
            if (!entry.is_object()) continue;
            Placement &p = placements[i];
            p.mode = modeFromKey(entry["mode"].get<std::string>(), p.mode);
            if (entry["side"].is_string()) p.side = entry["side"].get<std::string>() == "right" ? Side::Right : Side::Left;
        }
    }

    sejson::Mut savedOrder = saved["order"];
    if (!savedOrder.is_array()) return;
    std::vector<Module> next;
    for (size_t i = 0; i < savedOrder.size(); i++) {
        const std::string key = savedOrder[i].get<std::string>();
        for (size_t m = 0; m < MODULE_COUNT; m++) {
            const Module module = static_cast<Module>(m);
            if (key == keys[m] && std::find(next.begin(), next.end(), module) == next.end()) next.push_back(module);
        }
    }
    for (const Module module : drawOrder)
        if (std::find(next.begin(), next.end(), module) == next.end()) next.push_back(module);
    std::copy(next.begin(), next.end(), drawOrder.begin());
}

void save() {
    sejson::Mut config = SettingsManager::getConfigSettings();
    sejson::Mut saved = sejson::Mut::object();
    sejson::Mut modules = saved["modules"].set_object();
    for (size_t i = 0; i < MODULE_COUNT; i++) {
        sejson::Mut entry = modules[keys[i]].set_object();
        entry["mode"] = modeKey(placements[i].mode);
        entry["side"] = placements[i].side == Side::Right ? "right" : "left";
    }
    sejson::Mut savedOptions = saved["options"].set_object();
    savedOptions["fpsAdvanced"] = currentOptions.fpsAdvanced;
    savedOptions["memoryBar"] = currentOptions.memoryBar;
    sejson::Mut savedOrder = saved["order"].set_array();
    for (const Module module : drawOrder)
        savedOrder.push_back(std::string(keys[static_cast<size_t>(module)]));
    config["Overlay"] = saved;
    SettingsManager::saveConfigSettings(config);
}

static void recordFps(double fps) {
    const double now = fpsWindowClock.getTimeMsDouble();
    fpsRing[fpsHead] = {now, fps};
    fpsHead = (fpsHead + 1) % FPS_SAMPLES;
    fpsCount = std::min(fpsCount + 1, FPS_SAMPLES);

    double sum = 0, low = fps, high = fps;
    size_t used = 0;
    for (size_t i = 0; i < fpsCount; i++) {
        const FpsSample &s = fpsRing[(fpsHead + FPS_SAMPLES - 1 - i) % FPS_SAMPLES];
        if (now - s.atMs > FPS_WINDOW_MS) break;
        sum += s.fps;
        low = std::min(low, s.fps);
        high = std::max(high, s.fps);
        used++;
    }
    shown.fpsAverage = used ? sum / static_cast<double>(used) : fps;
    shown.fpsLow = low;
    shown.fpsHigh = high;
}

void setPasses(int passes) { shown.passes = passes; }

void beginFrame(bool isShown) {
    if (!timingNeeded()) {
        haveFrame = false;
        scriptAccumMs = 0;
        return;
    }
    if (isShown) {
        if (haveFrame) {
            const double dt = frameClock.getTimeMsDouble();
            if (dt > 0) {
                shown.fps = 1000.0 / dt;
                if (currentOptions.fpsAdvanced && visible(Module::FPS)) recordFps(shown.fps);
            }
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

static void sampleMemory() {
    if (!memoryNeeded()) {
        memorySampledOnce = false;
        Scratch::stopProjectMemoryCount();
        return;
    }
    if (!currentOptions.memoryBar) {
        Scratch::stopProjectMemoryCount();
    } else if (countingMemory && Scratch::stepProjectMemoryCount(MEMORY_COUNT_BUDGET_MS)) {
        countingMemory = false;
        sampled.breakdown = MemoryMonitor::breakdown(MemoryMonitor::lastStats());
    }
    if (memorySampledOnce && !memoryClock.hasElapsed(500)) return;
    memorySampledOnce = true;
    memoryClock.start();
    const OS::MemoryStats &stats = MemoryMonitor::lastStats();
    sampled.valid = true;
    sampled.processBytes = stats.processBytes;
    sampled.availableBytes = stats.availableBytes;
    countingMemory = true;
}

void endRender() {
#ifdef __XBOX360__
    const Xbox360FrameTimeScope overlayTime(xbox360FrameTimes.overlayUs);
#endif
    sampleMemory();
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
