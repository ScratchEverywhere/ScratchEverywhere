#pragma once
#include <cstdint>
#include <string>
#include <timer.hpp>
#include <utility>

namespace Replay {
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
    Timer timer{false, true};
    bool active = false;
    bool counted = false;
};

void recordFrameInputs();
void recordPass();
void recordFrameEnd();
void finishRecording();
} // namespace Replay
