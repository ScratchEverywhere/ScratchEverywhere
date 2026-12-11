#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <log.hpp>
#include <memory_monitor.hpp>
#include <timer.hpp>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace MemoryMonitor {

static OS::MemoryStats last;
static bool supported = false;

namespace {
size_t measuredWarningCost = 0;
constexpr size_t fallbackWarningReserve = 64 * 1024;
constexpr size_t minWarningReserve = 16 * 1024;
} // namespace

void setWarningCost(size_t bytes) {
    measuredWarningCost = bytes;
    releaseReserve();
    initReserve();
}

size_t warningReserveBytes() {
    return measuredWarningCost ? std::max(measuredWarningCost, minWarningReserve) : fallbackWarningReserve;
}

Thresholds defaultThresholds() {
    const size_t reserveFloor = warningReserveBytes() * 2;
#if defined(__NDS__)
    return {0.85f, 0.95f, 256 * 1024, 96 * 1024, reserveFloor};
#elif defined(__3DS__) || defined(WII) || defined(GAMECUBE) || defined(PSP) || defined(__PSP__) || defined(VITA)
    return {0.85f, 0.95f, 4 * 1024 * 1024, 2 * 1024 * 1024, reserveFloor};
#else
    return {0.85f, 0.95f, 0, 0, reserveFloor};
#endif
}

Pressure evaluate(const OS::MemoryStats &s, const Thresholds &t) {
    if (s.totalBytes == 0) return Pressure::Ok;

    const size_t avail = std::min(s.availableBytes, s.totalBytes);
    const float usedRatio = 1.0f - static_cast<float>(avail) / static_cast<float>(s.totalBytes);

    const bool critical = (t.criticalFreeBytes ? avail <= t.criticalFreeBytes : usedRatio >= t.criticalRatio) || avail <= t.reserveFloor;
    const bool low = t.lowFreeBytes ? avail <= t.lowFreeBytes : usedRatio >= t.lowRatio;
    Pressure result = critical ? Pressure::Critical : low ? Pressure::Low
                                                          : Pressure::Ok;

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

std::string formatBytes(size_t bytes) {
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

namespace {
struct Reclaimer {
    const char *name;
    ReclaimFn fn;
};
constexpr size_t maxReclaimers = 8;
Reclaimer reclaimers[maxReclaimers];
size_t reclaimerCount = 0;
} // namespace

void registerReclaimer(const char *name, ReclaimFn fn) {
    if (reclaimerCount >= maxReclaimers) {
        Log::logWarning(std::string("Too many memory reclaimers, ignoring ") + name);
        return;
    }
    reclaimers[reclaimerCount++] = {name, fn};
}

void reclaim(ReclaimLevel level) {
    for (size_t i = 0; i < reclaimerCount; i++)
        reclaimers[i].fn(level);
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
}

Action Controller::step(Pressure pressure, uint64_t nowMs) {
    switch (pressure) {
    case Pressure::Ok:
        warned = false;
        return Action::None;
    case Pressure::Low:
        if (!hasSoft || nowMs - lastSoftMs >= timing.softIntervalMs) {
            hasSoft = true;
            lastSoftMs = nowMs;
            return Action::ReclaimSoft;
        }
        return Action::None;
    case Pressure::Critical:
        if (!hasHard || nowMs - lastHardMs >= timing.hardIntervalMs) {
            hasHard = true;
            lastHardMs = nowMs;
            hasSoft = true;
            lastSoftMs = nowMs;
            return Action::ReclaimHard;
        }
        if (!warned) {
            warned = true;
            return Action::Warn;
        }
        return Action::None;
    }
    return Action::None;
}

Action Controller::afterHardReclaim(Pressure pressure) {
    if (pressure == Pressure::Critical && !warned) {
        warned = true;
        return Action::Warn;
    }
    return Action::None;
}

namespace {
Controller controller;
Pressure lastPressure = Pressure::Ok;
bool warningPending = false;
bool polledOnce = false;
} // namespace

namespace {
void *reserveBlock = nullptr;
} // namespace

void initReserve() {
    if (reserveBlock || !supported) return;
    reserveBlock = malloc(warningReserveBytes());
    if (reserveBlock) memset(reserveBlock, 0, warningReserveBytes());
}

void releaseReserve() {
    free(reserveBlock);
    reserveBlock = nullptr;
}

Pressure update(bool canReclaim) {
    static Timer clock;
    static Timer pollTimer;
    static bool loggedWhileWatching = false;
    if (polledOnce && !pollTimer.hasElapsedAndRestart(1000)) return lastPressure;
    polledOnce = true;
    pollTimer.start();

    Pressure pressure = refresh();
    if (!supported) return lastPressure = Pressure::Ok;

    if (!canReclaim) {
        if (pressure == Pressure::Critical && !loggedWhileWatching) Log::logWarning("Memory is critically low while loading: " + describe(last));
        loggedWhileWatching = pressure == Pressure::Critical;
        return lastPressure = pressure;
    }
    if (pressure == Pressure::Ok) initReserve();

    const uint64_t now = clock.getTimeMs();
    Action action = controller.step(pressure, now);

    if (action == Action::ReclaimSoft || action == Action::ReclaimHard) {
        const bool hard = action == Action::ReclaimHard;
        const std::string before = describe(last);
        reclaim(ReclaimLevel::Soft);
        if (hard) reclaim(ReclaimLevel::Hard);
        pressure = refresh();
        Log::log(std::string("Memory reclaim (") + (hard ? "hard" : "soft") + "): " + before + " -> " + describe(last));
        if (hard) action = controller.afterHardReclaim(pressure);
    }

    if (action == Action::Warn) {
        warningPending = true;
        Log::logWarning("Memory is critically low: " + describe(last));
    }
    return lastPressure = pressure;
}

bool takePendingWarning() {
    const bool pending = warningPending;
    warningPending = false;
    return pending;
}

} // namespace MemoryMonitor
