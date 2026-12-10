#pragma once

#define LIR_FUNC

namespace BytecodeJitLir {

inline constexpr int floatRegisters = 15;
inline constexpr int savedRegisters = 6;
inline constexpr bool floatToWordOverflowsToMinimum = false;

} // namespace BytecodeJitLir
