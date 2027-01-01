#include "blockExecutor.hpp"

Timer BlockExecutor::clock;
double BlockExecutor::frameClockMs = 0;
double BlockExecutor::timerStartMs = 0;
int BlockExecutor::dragPositionOffsetX;
int BlockExecutor::dragPositionOffsetY;
bool BlockExecutor::sortSprites = false;
bool BlockExecutor::spritesPendingDelete = false;
std::vector<Sprite *> BlockExecutor::deletedSprites;
uint64_t BlockExecutor::lastThreadId = 0;
uint64_t BlockExecutor::stoppedUpTo = 0;
bool BlockExecutor::yieldedFrame = false;
bool BlockExecutor::firstPass = true;
std::vector<ScriptThread *> BlockExecutor::threads;
