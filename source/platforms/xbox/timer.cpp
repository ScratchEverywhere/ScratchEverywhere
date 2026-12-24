#include <chrono>
#include <timer.hpp>
static uint64_t nowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
Timer::Timer(bool begin) {
    if (begin) start();
}
void Timer::start() { startTime = nowNs(); }
uint64_t Timer::getTimeMs() { return (nowNs() - startTime) / 1000000; }
double Timer::getTimeMsDouble() { return (nowNs() - startTime) / 1000000.0; }
