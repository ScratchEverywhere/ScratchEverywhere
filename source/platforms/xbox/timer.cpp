#include <timer.hpp>
#include <chrono>

static uint64_t nowNs(bool realTime) {
    if (!realTime && Timer::virtualClockActive()) return static_cast<uint64_t>(Timer::virtualClockNs());
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

Timer::Timer(const bool autoStart, const bool realTime) : realTime(realTime) {
    if (autoStart) start();
}

void Timer::start() {
    startTime = nowNs(realTime);
}

uint64_t Timer::getTimeMs() {
    const uint64_t current = nowNs(realTime);
    return current >= startTime ? (current - startTime) / 1000000 : 0;
}

double Timer::getTimeMsDouble() {
    const uint64_t current = nowNs(realTime);
    return current >= startTime ? static_cast<double>(current - startTime) / 1000000.0 : 0.0;
}
