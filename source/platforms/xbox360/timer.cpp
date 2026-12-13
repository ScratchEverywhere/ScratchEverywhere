#include <time.h>
#include <timer.hpp>

static uint64_t nowNs(bool realTime) {
    if (!realTime && Timer::virtualClockActive()) return static_cast<uint64_t>(Timer::virtualClockNs());
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return static_cast<uint64_t>(now.tv_sec) * 1000000000ULL + static_cast<uint64_t>(now.tv_nsec);
}

Timer::Timer(const bool autoStart, const bool realTime) : startTime(0), realTime(realTime) {
    if (autoStart) start();
}

void Timer::start() { startTime = nowNs(realTime); }
uint64_t Timer::getTimeMs() { return (nowNs(realTime) - startTime) / 1000000; }
double Timer::getTimeMsDouble() { return static_cast<double>(nowNs(realTime) - startTime) / 1000000.0; }
