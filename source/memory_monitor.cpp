#include <algorithm>
#include <cstdio>
#include <log.hpp>
#include <memory_monitor.hpp>

namespace MemoryMonitor {

static OS::MemoryStats last;
static bool supported = false;

Thresholds defaultThresholds() {
#if defined(__NDS__)
    return {0.85f, 0.95f, 256 * 1024, 96 * 1024};
#elif defined(__3DS__) || defined(WII) || defined(GAMECUBE) || defined(PSP) || defined(__PSP__) || defined(VITA)
    return {0.85f, 0.95f, 4 * 1024 * 1024, 2 * 1024 * 1024};
#else
    return {0.85f, 0.95f, 0, 0};
#endif
}

Pressure evaluate(const OS::MemoryStats &s, const Thresholds &t) {
    if (s.totalBytes == 0) return Pressure::Ok;

    const size_t avail = std::min(s.availableBytes, s.totalBytes);
    const float usedRatio = 1.0f - static_cast<float>(avail) / static_cast<float>(s.totalBytes);

    Pressure result = Pressure::Ok;
    if (usedRatio >= t.criticalRatio || (t.criticalFreeBytes && avail <= t.criticalFreeBytes)) result = Pressure::Critical;
    else if (usedRatio >= t.lowRatio || (t.lowFreeBytes && avail <= t.lowFreeBytes)) result = Pressure::Low;

    if (result != Pressure::Critical && s.secondaryTotal) {
        OS::MemoryStats secondary;
        secondary.totalBytes = s.secondaryTotal;
        secondary.availableBytes = s.secondaryAvailable;
        result = std::max(result, evaluate(secondary, t));
    }
    return result;
}

bool isSupported() { return supported; }

Pressure refresh() {
    OS::MemoryStats s;
    supported = OS::getMemoryStats(s);
    if (!supported) return Pressure::Ok;
    last = s;
    return evaluate(s, defaultThresholds());
}

const OS::MemoryStats &lastStats() { return last; }

static std::string formatBytes(size_t bytes) {
    char buf[32];
    const double mib = bytes / (1024.0 * 1024.0);
    if (mib >= 1024.0) snprintf(buf, sizeof(buf), "%.2f GiB", mib / 1024.0);
    else if (mib >= 1.0) snprintf(buf, sizeof(buf), "%.1f MiB", mib);
    else snprintf(buf, sizeof(buf), "%.0f KiB", bytes / 1024.0);
    return buf;
}

std::string describe(const OS::MemoryStats &s) {
    if (s.totalBytes == 0) return "memory stats unavailable";
    const size_t avail = std::min(s.availableBytes, s.totalBytes);
    const size_t used = s.totalBytes - avail;
    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", static_cast<int>(100.0 * used / s.totalBytes + 0.5));

    std::string out = formatBytes(used) + " used / " + formatBytes(s.totalBytes) + " (" + pct + "), " + formatBytes(avail) + " available";
    if (s.processBytes) out += ", process " + formatBytes(s.processBytes);
    if (s.largestFreeBlock) out += ", largest free block " + formatBytes(s.largestFreeBlock);
    if (s.secondaryTotal) out += ", secondary pool " + formatBytes(s.secondaryAvailable) + " free of " + formatBytes(s.secondaryTotal);
    return out;
}

void logStats(const char *reason) {
    refresh();
    if (!supported) {
        Log::log(std::string("Memory (") + reason + "): not available on this platform.");
        return;
    }
    Log::log(std::string("Memory (") + reason + "): " + describe(last));
}

} // namespace MemoryMonitor
