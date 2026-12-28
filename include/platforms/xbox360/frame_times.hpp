#pragma once
#include <cstdint>
#include <timer.hpp>

/// Running totals of what the main thread spent its time on, for the renderer's slow frame log.
/// Costumes and sounds that scripts load count toward scripts as well.
struct Xbox360FrameTimes {
    uint64_t scriptsUs = 0, costumesUs = 0, soundsUs = 0, overlayUs = 0;
    uint64_t costumes = 0, sounds = 0;
};

inline Xbox360FrameTimes xbox360FrameTimes;

/// Adds its own lifetime to one of the totals.
class Xbox360FrameTimeScope {
  public:
    explicit Xbox360FrameTimeScope(uint64_t &totalUs) : totalUs_(totalUs), timer_(true, true) {}
    ~Xbox360FrameTimeScope() { totalUs_ += static_cast<uint64_t>(timer_.getTimeMsDouble() * 1000.0); }
    Xbox360FrameTimeScope(const Xbox360FrameTimeScope &) = delete;
    Xbox360FrameTimeScope &operator=(const Xbox360FrameTimeScope &) = delete;

  private:
    uint64_t &totalUs_;
    Timer timer_;
};
