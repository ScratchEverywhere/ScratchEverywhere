#include <SDL.h>
#include <timer.hpp>

static inline uint64_t nowNs(bool realTime) {
    if (!realTime && Timer::virtualClockActive()) return static_cast<uint64_t>(Timer::virtualClockNs());
    return SDL_GetPerformanceCounter() * 100000u; // 10 kHz clock -> 100 us per tick
}

Timer::Timer(const bool autoStart, const bool realTime) : startTime(0), realTime(realTime) {
    if (autoStart) start();
}

void Timer::start() {
    startTime = nowNs(realTime);
}

uint64_t Timer::getTimeMs() {
    return (nowNs(realTime) - startTime) / 1000000u;
}

double Timer::getTimeMsDouble() {
    return static_cast<double>(nowNs(realTime) - startTime) / 1000000.0;
}
