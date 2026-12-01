#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <utility>

namespace Replay {
extern std::atomic<int64_t> clockNs;

bool replaying();
bool recording();

void configure(const std::string &replayFile, const std::string &id, double budgetMs, const std::string &recordFile);
bool begin();

std::pair<bool, bool> stepFrame();

void recordFrameInputs();
void recordPass();
void recordFrameEnd();
void finishRecording();
} // namespace Replay
