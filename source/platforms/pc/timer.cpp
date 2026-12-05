
#include <chrono>
#include <replay.hpp>
#include <timer.hpp>

#ifdef SE_REPLAY_SUPPORTED
std::atomic<int64_t> Replay::clockNs{-1};
#endif

static inline uint64_t nowNs() {
#ifdef SE_REPLAY_SUPPORTED
    const int64_t virtualNs = Replay::clockNs.load(std::memory_order_relaxed);
    if (virtualNs >= 0) return static_cast<uint64_t>(virtualNs);
#endif
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::high_resolution_clock::now().time_since_epoch()).count();
}

Timer::Timer(const bool autoStart) {
    if (autoStart) start();
}

void Timer::start() {
    startTime = nowNs();
}

uint64_t Timer::getTimeMs() {
    uint64_t currentTime = nowNs();
    uint64_t diffNs = currentTime - startTime;
    return diffNs / 1000000;
}

double Timer::getTimeMsDouble() {
    uint64_t currentTime = nowNs();

    uint64_t diffNs = currentTime - startTime;
    return static_cast<double>(diffNs) / 1000000.0;
}
