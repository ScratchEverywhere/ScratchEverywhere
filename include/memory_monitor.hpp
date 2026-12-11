#pragma once
#include <cstdint>
#include <os.hpp>
#include <se_export.hpp>
#include <string>

namespace MemoryMonitor {

enum class Pressure {
    Ok,
    Low,
    Critical,
};

struct Thresholds {
    // Pressure is Low/Critical when used/total reaches these ratios, unless a floor below is set...
    float lowRatio;
    float criticalRatio;
    // ...in which case, when non-zero, available bytes falling to the floor is used instead (small platforms).
    size_t lowFreeBytes;
    size_t criticalFreeBytes;
    size_t reserveFloor;
};

SE_EXPORT size_t warningReserveBytes();

SE_EXPORT void setWarningCost(size_t bytes);

SE_EXPORT void initReserve();
SE_EXPORT void releaseReserve();

SE_EXPORT Thresholds defaultThresholds();

SE_EXPORT Pressure evaluate(const OS::MemoryStats &stats, const Thresholds &t);

SE_EXPORT bool isSupported();

SE_EXPORT Pressure refresh();

SE_EXPORT const OS::MemoryStats &lastStats();

SE_EXPORT std::string formatBytes(size_t bytes);

SE_EXPORT std::string describe(const OS::MemoryStats &stats);

SE_EXPORT void logStats(const char *reason);

enum class ReclaimLevel {
    Soft,
    Hard,
};

using ReclaimFn = void (*)(ReclaimLevel);

SE_EXPORT void registerReclaimer(const char *name, ReclaimFn fn);

SE_EXPORT void reclaim(ReclaimLevel level);

enum class Action {
    None,
    ReclaimSoft,
    ReclaimHard,
    Warn,
};

class SE_EXPORT Controller {
  public:
    struct Timing {
        uint64_t softIntervalMs = 2000;
        uint64_t hardIntervalMs = 5000;
    };

    Controller() = default;
    explicit Controller(Timing timing) : timing(timing) {}

    Action step(Pressure pressure, uint64_t nowMs);
    Action afterHardReclaim(Pressure pressure);

  private:
    Timing timing;
    bool hasSoft = false, hasHard = false;
    uint64_t lastSoftMs = 0, lastHardMs = 0;
    bool warned = false;
};

SE_EXPORT Pressure update(bool canReclaim = true);

SE_EXPORT bool takePendingWarning();

} // namespace MemoryMonitor
