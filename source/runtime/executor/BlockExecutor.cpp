#include "blockExecutor.hpp"

Timer BlockExecutor::clock;
double BlockExecutor::frameClockMs = 0;
double BlockExecutor::timerStartMs = 0;
int BlockExecutor::dragPositionOffsetX;
int BlockExecutor::dragPositionOffsetY;
bool BlockExecutor::sortSprites = false;
bool BlockExecutor::spritesPendingDelete = false;
bool BlockExecutor::stopClicked = false;
std::vector<ScriptThread *> BlockExecutor::threads;
