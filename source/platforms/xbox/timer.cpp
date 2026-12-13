#include <timer.hpp>
#include <windows.h>

static uint64_t nowNs(bool realTime) {
    if (!realTime && Timer::virtualClockActive()) return static_cast<uint64_t>(Timer::virtualClockNs());
    static uint64_t freq = 0;
    if (freq == 0) {
        LARGE_INTEGER li;
        QueryPerformanceFrequency(&li);
        freq = static_cast<uint64_t>(li.QuadPart);
        if (freq == 0) return 0;
    }
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    const uint64_t ticks = static_cast<uint64_t>(li.QuadPart);
    return (ticks / freq) * 1000000000ULL + (ticks % freq) * 1000000000ULL / freq;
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
