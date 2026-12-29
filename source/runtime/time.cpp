#include "time.hpp"
#include <chrono>
#include <cmath>
#include <cstddef>
#include <ctime>

#ifdef __VFLASH__
#include <SDL.h>
#endif

namespace {
double virtualUnixMs = -1;

std::tm localCalendar() {
    if (virtualUnixMs >= 0) {
        const time_t virtualTime = static_cast<time_t>(virtualUnixMs / 1000.0);
        std::tm calendar{};
#if defined(_WIN32) && !defined(__XBOX__)
        gmtime_s(&calendar, &virtualTime);
#else
        gmtime_r(&virtualTime, &calendar);
#endif
        return calendar;
    }
    const time_t unixTime = time(nullptr);
    return *localtime(&unixTime);
}
} // namespace

int TimeSE::getHours() {
    return localCalendar().tm_hour;
}

int TimeSE::getMinutes() {
    return localCalendar().tm_min;
}

int TimeSE::getSeconds() {
    return localCalendar().tm_sec;
}

int TimeSE::getDay() {
    return localCalendar().tm_mday;
}

int TimeSE::getDayOfWeek() {
    return localCalendar().tm_wday + 1;
}

int TimeSE::getMonth() {
    return localCalendar().tm_mon + 1;
}

int TimeSE::getYear() {
    return localCalendar().tm_year + 1900;
}

double TimeSE::getDaysSince2000() {
    if (virtualUnixMs >= 0) return (std::floor(virtualUnixMs) - 946684800000.0) / 86400000.0;
#if defined(__VFLASH__)
    return (static_cast<double>(SDL_GetPerformanceCounter()) * 0.1) / 86400000.0;
#else
    const auto now = std::chrono::system_clock::now();
    static const auto start = [] {
        struct tm start_tm = {.tm_sec = 0, .tm_min = 0, .tm_hour = 0, .tm_mday = 1, .tm_mon = 0, .tm_year = 2000 - 1900};
        return std::chrono::system_clock::from_time_t(mktime(&start_tm));
    }();

    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();

    return millis / 86400000.0;
#endif
}

int64_t TimeSE::getUnixSeconds() {
    if (virtualUnixMs >= 0) return static_cast<int64_t>(virtualUnixMs / 1000.0);
    return static_cast<int64_t>(time(nullptr));
}

void TimeSE::setVirtualUnixMs(double unixMs) {
    virtualUnixMs = unixMs;
}

double TimeSE::getVirtualUnixMs() {
    return virtualUnixMs;
}
