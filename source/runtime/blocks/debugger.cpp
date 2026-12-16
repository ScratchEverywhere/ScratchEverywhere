#include "blockUtils.hpp"
#include <chrono>
#include <log.hpp>
#include <string>
#include <unordered_map>
#ifdef ENABLE_INSPECTOR
#include <inspector.hpp>
#endif
#ifdef SE_BYTECODE_STATS
#include <bytecode_executor.hpp>
#endif

SCRATCH_BLOCK(debugger, log) {
    std::string arg0;
    if (!Scratch::getInputValueAs(block, "arg0", thread, sprite, arg0)) return BlockResult::REPEAT;

#ifdef SE_BYTECODE_STATS
    arg0 += BytecodeExecutor::takeStatsReport();
#endif
    Log::log("[PROJECT] " + arg0);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(debugger, log, {"arg0", BytecodeStackKind::String});

SCRATCH_BLOCK(debugger, warn) {
    std::string arg0;
    if (!Scratch::getInputValueAs(block, "arg0", thread, sprite, arg0)) return BlockResult::REPEAT;

    Log::logWarning("[PROJECT] " + arg0);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(debugger, warn, {"arg0", BytecodeStackKind::String});

SCRATCH_BLOCK(debugger, error) {
    std::string arg0;
    if (!Scratch::getInputValueAs(block, "arg0", thread, sprite, arg0)) return BlockResult::REPEAT;

    Log::logError("[PROJECT] " + arg0);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(debugger, error, {"arg0", BytecodeStackKind::String});

SCRATCH_BLOCK(debugger, breakpoint) {
#ifdef ENABLE_INSPECTOR
    if (Inspector::active) {
        Inspector::paused = true;
        Inspector::stepsRemaining = 0;
        Log::log("[PROJECT] Breakpoint hit, project paused");
    } else {
        Log::logWarning("[PROJECT] Breakpoint ignored: run with --inspector to enable pausing");
    }
#else
    Log::logWarning("[PROJECT] Breakpoint ignored: this build has no inspector (SE_INSPECTOR)");
#endif
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(debugger, breakpoint);

namespace {
using DebuggerClock = std::chrono::steady_clock;
std::unordered_map<std::string, DebuggerClock::time_point> debuggerTimers;
} // namespace

SCRATCH_BLOCK(debugger, startTimer) {
    std::string label;
    if (!Scratch::getInputValueAs(block, "arg0", thread, sprite, label)) return BlockResult::REPEAT;

    debuggerTimers[label] = DebuggerClock::now();
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(debugger, startTimer, {"arg0", BytecodeStackKind::String});

SCRATCH_BLOCK(debugger, stopTimer) {
    std::string label;
    if (!Scratch::getInputValueAs(block, "arg0", thread, sprite, label)) return BlockResult::REPEAT;

    auto it = debuggerTimers.find(label);
    if (it == debuggerTimers.end()) {
        Log::logWarning("[PROJECT] Timer \"" + label + "\" was never started");
        return BlockResult::CONTINUE;
    }
    const double ms = std::chrono::duration<double, std::milli>(DebuggerClock::now() - it->second).count();
    debuggerTimers.erase(it);
    Log::log("[PROJECT] Timer \"" + label + "\": " + std::to_string(ms) + " ms");
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(debugger, stopTimer, {"arg0", BytecodeStackKind::String});
