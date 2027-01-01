#include <ogc/lwp_watchdog.h>
#include <ogc/system.h>
#include <timer.hpp>

static uint64_t nowNs(bool realTime) {
    if (!realTime && Timer::virtualClockActive()) return static_cast<uint64_t>(Timer::virtualClockNs());
    const uint64_t ticks = gettime();
    constexpr uint64_t ticksPerSecond = static_cast<uint64_t>(TB_TIMER_CLOCK) * 1000ULL;
    return (ticks / ticksPerSecond) * 1000000000ULL + (ticks % ticksPerSecond) * 1000000000ULL / ticksPerSecond;
}

Timer::Timer(const bool autoStart, const bool realTime) : realTime(realTime) {
    if (autoStart) start();
}

void Timer::start() {
    startTime = nowNs(realTime);
}

uint64_t Timer::getTimeMs() {
    return (nowNs(realTime) - startTime) / 1000000;
}

double Timer::getTimeMsDouble() {
    return static_cast<double>(nowNs(realTime) - startTime) / 1000000.0;
}
