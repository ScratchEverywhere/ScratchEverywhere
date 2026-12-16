#include <chrono>
#include <timer.hpp>

static inline uint64_t nowNs(bool realTime) {
    if (!realTime && Timer::virtualClockActive()) return static_cast<uint64_t>(Timer::virtualClockNs());
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::high_resolution_clock::now().time_since_epoch()).count();
}

Timer::Timer(const bool autoStart, const bool realTime) : realTime(realTime) {
    if (autoStart) start();
}

void Timer::start() {
    startTime = nowNs(realTime);
}

uint64_t Timer::getTimeMs() {
    uint64_t currentTime = nowNs(realTime);
    uint64_t diffNs = currentTime - startTime;
    return diffNs / 1000000;
}

double Timer::getTimeMsDouble() {
    uint64_t currentTime = nowNs(realTime);
    uint64_t diffNs = currentTime - startTime;
    return static_cast<double>(diffNs) / 1000000.0;
}
