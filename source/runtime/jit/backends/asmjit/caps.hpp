#pragma once

#include <cstdint>

#define LIR_FUNC

namespace BytecodeJitLir {

inline constexpr int floatRegisters = 15;
inline constexpr int savedRegisters = 6;
inline constexpr int integerRegisters = 12;
inline constexpr bool hasSqrt = true;
inline constexpr bool floatToWordOverflowsToMinimum = true;

} // namespace BytecodeJitLir
