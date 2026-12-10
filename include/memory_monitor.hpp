#pragma once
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
    // Pressure is Low/Critical when used/total reaches these ratios...
    float lowRatio;
    float criticalRatio;
    // ...or, when non-zero, when available bytes fall to these floors (for our less powerful platforms).
    size_t lowFreeBytes;
    size_t criticalFreeBytes;
};

SE_EXPORT Thresholds defaultThresholds();

SE_EXPORT Pressure evaluate(const OS::MemoryStats &stats, const Thresholds &t);

SE_EXPORT bool isSupported();

SE_EXPORT Pressure refresh();

SE_EXPORT const OS::MemoryStats &lastStats();

SE_EXPORT std::string describe(const OS::MemoryStats &stats);

SE_EXPORT void logStats(const char *reason);

} // namespace MemoryMonitor
