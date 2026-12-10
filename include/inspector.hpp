#pragma once
#include <se_export.hpp>
#include <string>

namespace Inspector {
SE_EXPORT void init();
SE_EXPORT void processCommands();
/** Cheap check for queued commands; runs them if there are any. Safe to call between script passes. */
SE_EXPORT void processPending();
/** Wakes and stops the reader thread and restores the terminal. Call before exiting. */
SE_EXPORT void shutdown();
/** True once the user asked to quit from the prompt (quit/exit, Ctrl+D, Ctrl+C). */
SE_EXPORT bool quitRequested();
/** Prints text without corrupting a half-typed prompt line. */
SE_EXPORT void print(const std::string &text);
/** Reports watched variables that changed. Called once per frame, and right after a forced step. */
SE_EXPORT void pollWatches();

SE_EXPORT extern bool active;
SE_EXPORT extern bool paused;
SE_EXPORT extern int stepsRemaining;
} // namespace Inspector
