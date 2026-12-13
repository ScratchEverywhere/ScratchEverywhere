#pragma once
#include <cstdint>
#include <se_export.hpp>
#include <string>

namespace Overlay {

enum class Module : uint8_t {
    Recording,
    Replay,
    FPS,
    ScriptTime,
    FrameTime,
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

struct Stats {
    double fps = 0;
    double scriptMs = 0;
    double renderMs = 0;
    double frameMs = 0;
};

constexpr size_t MODULE_COUNT = static_cast<size_t>(Module::Count);

SE_EXPORT Placement &placement(Module module);
SE_EXPORT bool visible(Module module);

SE_EXPORT const Stats &stats();

SE_EXPORT void beginFrame(bool shown = true);
SE_EXPORT void endScripts();
SE_EXPORT void beginRender();
SE_EXPORT void endRender();

SE_EXPORT std::string formatMs(double ms);

} // namespace Overlay
