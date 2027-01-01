#pragma once
#include "bytecode.hpp"

#ifdef SE_JIT

namespace BytecodePoll {

/// Runs the slice of a script that only polls ("forever, if <key pressed>") without entering native code.
bool runSlice(BytecodeThread &thread);

} // namespace BytecodePoll

#endif
