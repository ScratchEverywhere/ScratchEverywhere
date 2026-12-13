#pragma once
#include <array>
#include <cstdint>
#include <memory_monitor.hpp>
#include <se_export.hpp>
#include <string>

namespace Overlay {

enum class Module : uint8_t {
    Recording,
    Replay,
    FPS,
    Memory,
    ScriptTime,
    FrameTime,
    Sprites,
    Runtime,
    Passes,
    Turbo,
    Count,
};

enum class Mode : uint8_t { Never,
                            Always,
                            DebugOnly };
enum class Side : uint8_t { Left,
                            Right };

struct Placement {
    Mode mode;
    Side side;
};

struct Options {
    bool fpsAdvanced = false;
    bool memoryBar = false;
};

struct Memory {
    bool valid = false;
    size_t processBytes = 0;
    size_t availableBytes = 0;
    MemoryMonitor::Breakdown breakdown;
};

struct Stats {
    double fps = 0;
    double fpsAverage = 0;
    double fpsLow = 0;
    double fpsHigh = 0;
    double scriptMs = 0;
    double renderMs = 0;
    double frameMs = 0;
    int passes = 0;
};

constexpr size_t MODULE_COUNT = static_cast<size_t>(Module::Count);

SE_EXPORT Placement &placement(Module module);
SE_EXPORT Options &options();
SE_EXPORT const Memory &memory();
SE_EXPORT bool visible(Module module);

SE_EXPORT const std::array<Module, MODULE_COUNT> &order();
SE_EXPORT void moveTo(Module module, size_t position);
SE_EXPORT const char *key(Module module);
SE_EXPORT bool shift(Module module, int direction);

SE_EXPORT void load();
SE_EXPORT void save();
SE_EXPORT void resetLayout();

SE_EXPORT const Stats &stats();

SE_EXPORT void beginFrame(bool shown = true);
SE_EXPORT void endScripts();
SE_EXPORT void beginRender();
SE_EXPORT void endRender();
SE_EXPORT void setPasses(int passes);

SE_EXPORT std::string formatMs(double ms);

} // namespace Overlay
