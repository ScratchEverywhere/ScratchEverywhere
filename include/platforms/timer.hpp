#pragma once
#include <cstdint>
#include <se_export.hpp>

class SE_EXPORT Timer {
  private:
    uint64_t startTime;
    bool realTime;
    inline static int64_t virtualNs = -1;

  public:
    Timer(const bool autoStart = true, const bool realTime = false);

    inline static int64_t (*clockSource)() = nullptr;

    static void setVirtualClock(int64_t ns) { virtualNs = ns; }
    static bool virtualClockActive() { return clockSource != nullptr || virtualNs >= 0; }
    static int64_t virtualClockNs() { return clockSource ? clockSource() : virtualNs; }
    /**
     * Starts the clock.
     */
    void start();

    /** Restore an elapsed duration on this timer without advancing its virtual/real clock */
    void setElapsedMs(double elapsedMs) {
        start();
        uint64_t elapsedNs = elapsedMs <= 0.0 ? 0u : static_cast<uint64_t>(elapsedMs * 1000000.0);
        if (elapsedNs > startTime) startTime = 0;
        else startTime -= elapsedNs;
    }

    /**
     * Gets the amount of time passed in milliseconds.
     * @return time passed (in ms)
     */
    uint64_t getTimeMs();

    double getTimeMsDouble();

    uint64_t getClockMs() {
        const uint64_t elapsedNs = static_cast<uint64_t>(getTimeMsDouble() * 1000000.0 + 0.5);
        return (startTime + elapsedNs) / 1000000 - startTime / 1000000;
    }

    /**
     * Checks if enough time, in milliseconds, has passed since the timer started.
     * @return True if enough time has passed, False otherwise.
     */
    bool hasElapsed(int ms) {
        if (ms <= 0) return true;
        return getTimeMs() >= static_cast<uint64_t>(ms);
    }

    /**
     * Checks if enough time, in milliseconds, has passed since the timer started, and automatically restarts if true.
     * @return True if enough time has passed, False otherwise.
     */
    bool hasElapsedAndRestart(int ms) {
        if (hasElapsed(ms)) {
            start();
            return true;
        }
        return false;
    }
};
