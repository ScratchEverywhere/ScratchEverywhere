#pragma once

#include <sljitLir.h>

#define LIR_FUNC SLJIT_FUNC

namespace BytecodeJitLir {

#ifdef SE_SLJIT_SOFT_F64
inline constexpr int floatRegisters = SLJIT_NUMBER_OF_FLOAT_REGISTERS - 2 < 13 ? SLJIT_NUMBER_OF_FLOAT_REGISTERS - 2 : 13;
#else
inline constexpr int floatRegisters = SLJIT_NUMBER_OF_FLOAT_REGISTERS;
#endif
inline constexpr int savedRegisters = SLJIT_NUMBER_OF_SAVED_REGISTERS;
inline constexpr int integerRegisters = SLJIT_NUMBER_OF_REGISTERS;
inline constexpr bool hasSqrt =
#if defined(SE_SLJIT_SOFT_F64)
    false;
#elif (defined SLJIT_CONFIG_X86_64 && SLJIT_CONFIG_X86_64) || (defined SLJIT_CONFIG_ARM_64 && SLJIT_CONFIG_ARM_64) || (defined SLJIT_CONFIG_ARM_32 && SLJIT_CONFIG_ARM_32) || (defined(__XBOX360__) && defined SLJIT_CONFIG_PPC && SLJIT_CONFIG_PPC)
    true;
#else
    false;
#endif
inline constexpr bool floatToWordOverflowsToMinimum =
#if (defined SLJIT_CONFIG_X86 && SLJIT_CONFIG_X86)
    true;
#else
    false;
#endif

} // namespace BytecodeJitLir
