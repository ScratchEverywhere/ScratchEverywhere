#pragma once

#include <cstdint>

#define LIR_FUNC

namespace BytecodeJitLir {

inline constexpr int floatRegisters = 15;
inline constexpr int savedRegisters = 8;
inline constexpr int integerRegisters = 14;
inline constexpr bool hasSqrt = true;
inline constexpr bool floatToWordOverflowsToMinimum = true;

} // namespace BytecodeJitLir
