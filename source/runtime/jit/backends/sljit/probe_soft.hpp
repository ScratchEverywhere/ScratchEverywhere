#pragma once

#include "../../ir/lir.hpp"
#include "soft_f64.hpp"

#ifdef SE_SLJIT_SOFT_F64

#include "../../jit_word.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>

namespace BytecodeJitInternal {

namespace softProbe {

struct Results {
    BytecodeJitLir::Word words[16];
    double doubles[16];
    int integers[2];
    double in[10], out[10];
};

inline double LIR_FUNC callee(double value, BytecodeJitLir::Word count) { return value * static_cast<double>(count) + 0.5; }
inline double LIR_FUNC calleeFF(double a, double b) { return a - b * 2.0; }
inline BytecodeJitLir::Word LIR_FUNC calleeWFFW(double a, double b, BytecodeJitLir::Word c) { return static_cast<BytecodeJitLir::Word>(a * 10.0 + b) + c; }
inline double LIR_FUNC calleePP(void *a, void *b) { return static_cast<double>(*static_cast<int *>(a) + *static_cast<int *>(b)) / 4.0; }
inline void LIR_FUNC calleeVPFF(void *p, double a, double b) { *static_cast<double *>(p) = a * b; }
inline void LIR_FUNC calleeVPFW(void *p, double a, BytecodeJitLir::Word w) { *static_cast<double *>(p) = a + static_cast<double>(w); }
inline double LIR_FUNC calleeFW(BytecodeJitLir::Word w) { return static_cast<double>(w) * 0.25; }

inline bool run(void (*report)(const char *message, const char *detail), bool accurateMode) {
    namespace lir = BytecodeJitLir;
    using lir::Word;

    struct Mode {
        explicit Mode(bool accurate) { lir::SoftF64::forceMode(accurate, true); }
        ~Mode() { lir::SoftF64::forceMode(false, false); }
    } mode(accurateMode);

    lir::Builder *b = lir::createCompiler(lir::sljitOps);
    if (b == nullptr) return false;

    const auto word = [&](int index, lir::Opnd reg) { lir::emitOp1(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, words) + index * sizeof(Word)), reg, 0); };
    const auto number = [&](int index, lir::Opnd freg) { lir::emitFOp1(b, lir::MOV_F64, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, doubles) + index * sizeof(double)), freg, 0); };
    const auto test = [&](int index, lir::Cond type, double x, double y) {
        lir::emitOp1(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, words) + index * sizeof(Word)), lir::IMM, 0);
        lir::emitFSet64(b, lir::FR0, x);
        lir::emitFSet64(b, lir::FR1, y);
        lir::Jump *taken = lir::emitFCmp(b, type, lir::FR0, 0, lir::FR1, 0);
        lir::Jump *end = lir::emitJump(b, lir::JUMP);
        lir::setLabel(taken, lir::emitLabel(b));
        lir::emitOp1(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, words) + index * sizeof(Word)), lir::IMM, 1);
        lir::setLabel(end, lir::emitLabel(b));
    };

    lir::emitEnter(b, LIR_ARGS1(W, P), 5, 6, 4, 0);

    lir::emitFSet64(b, lir::FR0, 3.25);
    lir::emitFSet64(b, lir::FR1, -2.5);
    lir::emitFOp2(b, lir::ADD_F64, lir::FR2, 0, lir::FR0, 0, lir::FR1, 0);
    number(0, lir::FR2);
    lir::emitFOp2(b, lir::SUB_F64, lir::FR2, 0, lir::FR0, 0, lir::FR1, 0);
    number(1, lir::FR2);
    lir::emitFOp2(b, lir::MUL_F64, lir::FR2, 0, lir::FR0, 0, lir::FR1, 0);
    number(2, lir::FR2);
    lir::emitFOp2(b, lir::DIV_F64, lir::FR2, 0, lir::FR0, 0, lir::FR1, 0);
    number(3, lir::FR2);
    lir::emitFOp1(b, lir::ABS_F64, lir::FR3, 0, lir::FR1, 0);
    number(4, lir::FR3);

    lir::emitFOp1(b, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, doubles)));
    lir::emitOp1(b, lir::MOV, lir::R2, 0, lir::S0, 0);
    lir::emitFOp2(b, lir::ADD_F64, lir::FR1, 0, lir::MEM1(lir::R2), static_cast<Word>(offsetof(Results, doubles)), lir::FR0, 0);
    number(5, lir::FR1);

    lir::emitOp1(b, lir::MOV, lir::R0, 0, lir::IMM, -77);
    lir::emitFOp1(b, lir::CONV_F64_FROM_SW, lir::FR0, 0, lir::R0, 0);
    number(6, lir::FR0);
    lir::emitOp1(b, lir::MOV, lir::R1, 0, lir::IMM, 9);
    lir::emitFOp1(b, lir::CONV_F64_FROM_S32, lir::FR0, 0, lir::R1, 0);
    number(7, lir::FR0);

    lir::emitOp1(b, lir::MOV, lir::R2, 0, lir::IMM, 0x1234);
    lir::emitFSet64(b, lir::FR0, 123456.75);
    lir::emitFOp1(b, lir::CONV_SW_FROM_F64, lir::R0, 0, lir::FR0, 0);
    word(0, lir::R0);
    word(1, lir::R2);
    lir::emitFSet64(b, lir::FR0, -2.9);
    lir::emitFOp1(b, lir::CONV_S32_FROM_F64, lir::S1, 0, lir::FR0, 0);
    word(2, lir::S1);
    lir::emitFSet64(b, lir::FR0, 1e30);
    lir::emitFOp1(b, lir::CONV_SW_FROM_F64, lir::R0, 0, lir::FR0, 0);
    word(3, lir::R0);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    test(4, lir::UNORDERED, nan, 1.0);
    test(5, lir::UNORDERED, 1.0, 2.0);
    test(6, lir::UNORDERED_OR_NOT_EQUAL, nan, nan);
    test(7, lir::ORDERED_EQUAL, 1.0, 1.0);
    test(8, lir::ORDERED_EQUAL, nan, nan);
    test(9, lir::ORDERED_LESS, 1.0, 2.0);
    test(10, lir::ORDERED_GREATER_EQUAL, 2.0, 1.0);
    test(11, lir::UNORDERED_OR_GREATER_EQUAL, nan, 1.0);
    test(12, lir::ORDERED_GREATER_EQUAL, nan, 1.0);

    lir::emitFSet64(b, lir::FR0, 1.0);
    lir::emitFSet64(b, lir::FR1, 2.0);
    lir::emitFOp1(b, lir::CMP_F64 | lir::SET_F_LESS, lir::FR0, 0, lir::FR1, 0);
    lir::emitOpFlags(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, words) + 13 * sizeof(Word)), lir::F_LESS);

    lir::emitFSet64(b, lir::FR0, 1.5);
    lir::emitOp1(b, lir::MOV, lir::R0, 0, lir::IMM, 4);
    lir::emitICall(b, lir::CALL, LIR_ARGS2(F64, F64, W), lir::IMM, reinterpret_cast<Word>(&callee));
    number(8, lir::FR0);

    lir::emitFSet64(b, lir::FR0, 8.0);
    lir::emitFSet64(b, lir::FR1, 3.0);
    lir::emitICall(b, lir::CALL, LIR_ARGS2(F64, F64, F64), lir::IMM, reinterpret_cast<Word>(&calleeFF));
    number(9, lir::FR0);
    lir::emitFSet64(b, lir::FR0, 2.0);
    lir::emitFSet64(b, lir::FR1, 5.0);
    lir::emitOp1(b, lir::MOV, lir::R0, 0, lir::IMM, 7);
    lir::emitICall(b, lir::CALL, LIR_ARGS3(W, F64, F64, W), lir::IMM, reinterpret_cast<Word>(&calleeWFFW));
    word(14, lir::R0);
    lir::emitOp1(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, integers)), lir::IMM, 3);
    lir::emitOp1(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, integers) + sizeof(int)), lir::IMM, 6);
    lir::emitOp2(b, lir::ADD, lir::R0, 0, lir::S0, 0, lir::IMM, static_cast<Word>(offsetof(Results, integers)));
    lir::emitOp2(b, lir::ADD, lir::R1, 0, lir::S0, 0, lir::IMM, static_cast<Word>(offsetof(Results, integers) + sizeof(int)));
    lir::emitICall(b, lir::CALL, LIR_ARGS2(F64, P, P), lir::IMM, reinterpret_cast<Word>(&calleePP));
    number(10, lir::FR0);
    lir::emitFSet64(b, lir::FR0, 6.0);
    lir::emitFSet64(b, lir::FR1, 7.0);
    lir::emitOp2(b, lir::ADD, lir::R0, 0, lir::S0, 0, lir::IMM, static_cast<Word>(offsetof(Results, doubles) + 11 * sizeof(double)));
    lir::emitICall(b, lir::CALL, LIR_ARGS3V(P, F64, F64), lir::IMM, reinterpret_cast<Word>(&calleeVPFF));
    lir::emitFSet64(b, lir::FR0, 1.5);
    lir::emitOp2(b, lir::ADD, lir::R0, 0, lir::S0, 0, lir::IMM, static_cast<Word>(offsetof(Results, doubles) + 12 * sizeof(double)));
    lir::emitOp1(b, lir::MOV, lir::R1, 0, lir::IMM, 5);
    lir::emitICall(b, lir::CALL, LIR_ARGS3V(P, F64, W), lir::IMM, reinterpret_cast<Word>(&calleeVPFW));
    lir::emitOp1(b, lir::MOV, lir::R0, 0, lir::IMM, 10);
    lir::emitOp1(b, lir::MOV, lir::R4, 0, lir::IMM, reinterpret_cast<Word>(&calleeFW));
    lir::emitICall(b, lir::CALL, LIR_ARGS1(F64, W), lir::R4, 0);
    number(13, lir::FR0);

    for (int n = 0; n < 10; n++) {
        lir::emitFOp1(b, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, in) + n * sizeof(double)));
        lir::emitFOp1(b, lir::MOV_F64, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, out) + n * sizeof(double)), lir::FR0, 0);
    }

    lir::emitFSet64(b, lir::FR0, 4.0);
    lir::emitFSet64(b, lir::FR1, 2.0);
    lir::emitFOp1(b, lir::CMP_F64 | lir::SET_F_GREATER, lir::FR0, 0, lir::FR1, 0);
    lir::Jump *greater = lir::emitJump(b, lir::F_GREATER);
    lir::emitOp1(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, words) + 15 * sizeof(Word)), lir::IMM, 0);
    lir::Jump *join = lir::emitJump(b, lir::JUMP);
    lir::setLabel(greater, lir::emitLabel(b));
    lir::emitOp1(b, lir::MOV, lir::MEM1(lir::S0), static_cast<Word>(offsetof(Results, words) + 15 * sizeof(Word)), lir::IMM, 1);
    lir::setLabel(join, lir::emitLabel(b));

    lir::emitReturn(b, lir::MOV, lir::IMM, 0);

    void *machine = lir::generateCode(b);
    if (machine == nullptr) {
        report("could not generate the test program", nullptr);
        lir::freeCompiler(b);
        return false;
    }

    Results results = {};
    results.doubles[0] = 100.0;
    const double inf = std::numeric_limits<double>::infinity();
    const double samples[10] = {1.0000001, -123456.789, 1e-40, -1e-40, 1e39, -1e39, inf, std::numeric_limits<double>::quiet_NaN(), 5e-324, 0.1};
    for (int n = 0; n < 10; n++)
        results.in[n] = samples[n];
    reinterpret_cast<Word (*)(Results *)>(machine)(&results);
    lir::freeMachine(lir::sljitOps, machine);
    lir::freeCompiler(b);

    const Word *w = results.words;
    const double *d = results.doubles;
    const auto check = [report](const char *what, bool ok) {
        if (!ok) report("backend check failed", what);
        return ok;
    };
    bool ok = true;
    ok &= check("double arithmetic", d[0] == 0.75 && d[1] == 5.75 && d[2] == -8.125 && d[3] < -1.29999 && d[3] > -1.30001);
    ok &= check("double absolute value", d[4] == 2.5);
    ok &= check("double operands in memory", d[5] == 1.5);
    ok &= check("integer to double conversion", d[6] == -77.0 && d[7] == 9.0);
    ok &= check("truncating conversions", w[0] == 123456 && w[2] == -2 && w[3] == ((accurateMode || !lir::floatToWordOverflowsToMinimum) ? std::numeric_limits<int32_t>::max() : std::numeric_limits<int32_t>::min()));
    ok &= check("scratch registers survive double operations", w[1] == 0x1234);
    ok &= check("unordered comparison", w[4] == 1 && w[5] == 0 && w[6] == 1);
    ok &= check("ordered comparison", w[7] == 1 && w[8] == 0 && w[9] == 1 && w[10] == 1);
    ok &= check("ordered comparison with NaN", w[11] == 1 && w[12] == 0);
    ok &= check("comparison flags", w[13] == 1);
    ok &= check("calling a function with a double argument and result", d[8] == 6.5);
    ok &= check("calling with two doubles", d[9] == 2.0 && w[14] == 25 + 7);
    ok &= check("calling with pointers and a double result", d[10] == 2.25);
    ok &= check("calling with doubles and no result", d[11] == 42.0 && d[12] == 6.5);
    ok &= check("calling through a register", d[13] == 2.5);
    ok &= check("jumping on comparison flags", w[15] == 1);
    bool converted = true;
    for (int n = 0; n < 10; n++) {
        const double got = results.out[n], put = samples[n];
        if (put != put) {
            converted &= got != got;
        } else if (accurateMode) {
            converted &= got == put;
        } else {
            const float narrow = static_cast<float>(put);
            const bool tiny = narrow > -1.17549435e-38f && narrow < 1.17549435e-38f;
            const double expected = tiny ? (put < 0 ? -0.0 : 0.0) : static_cast<double>(narrow);
            const double error = got > expected ? got - expected : expected - got, size = expected < 0 ? -expected : expected;
            converted &= got == expected || (!tiny && error <= 1.2e-7 * size && got == got);
        }
    }
    ok &= check("converting doubles to and from registers", converted);
    return ok;
}

} // namespace softProbe

} // namespace BytecodeJitInternal

#endif
