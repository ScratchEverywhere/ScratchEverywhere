#include <playdate.hpp>
#include <timer.hpp>

static uint64_t nowNs(bool realTime) {
    if (!realTime && Timer::virtualClockActive()) return static_cast<uint64_t>(Timer::virtualClockNs());
    static uint32_t last = 0;
    static uint64_t wraps = 0;
    const uint32_t ms = se_pd->system->getCurrentTimeMilliseconds();
    if (ms < last) wraps += 1ULL << 32;
    last = ms;
    return (wraps + ms) * 1000000ULL;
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
