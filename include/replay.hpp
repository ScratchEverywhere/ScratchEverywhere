#pragma once
#include <cstdint>
#include <string>
#include <utility>

#if defined(__PC__) && !defined(LIBRETRO) && !defined(__UBUNTUTOUCH__)
#define SE_REPLAY_SUPPORTED
#include <atomic>

namespace Replay {
extern std::atomic<int64_t> clockNs;

bool replaying();
bool recording();

void configure(const std::string &replayFile, const std::string &id, double budgetMs, const std::string &recordFile);
bool begin();

std::pair<bool, bool> stepFrame();

class DrawScope {
  public:
    DrawScope();
    ~DrawScope();
    DrawScope(const DrawScope &) = delete;
    DrawScope &operator=(const DrawScope &) = delete;

  private:
    int64_t startNs = 0;
    bool active = false;
    bool counted = false;
};

void recordFrameInputs();
void recordPass();
void recordFrameEnd();
void finishRecording();
} // namespace Replay

#else

namespace Replay {
inline bool replaying() { return false; }
inline bool recording() { return false; }
inline void configure(const std::string &, const std::string &, double, const std::string &) {}
inline bool begin() { return true; }
inline std::pair<bool, bool> stepFrame() { return {false, false}; }
class DrawScope {
  public:
    DrawScope() {}
};
inline void recordFrameInputs() {}
inline void recordPass() {}
inline void recordFrameEnd() {}
inline void finishRecording() {}
} // namespace Replay

#endif
