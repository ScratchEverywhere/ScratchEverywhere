#include "lir.hpp"

#if defined(SE_JIT) && defined(SE_SLJIT_SOFT_F64)

#include "soft_f64.hpp"
#include <climits>
#include <cmath>

namespace {
bool requestedAccurate = false, fastUsable = true, forced = false, forcedAccurate = false;
} // namespace

namespace BytecodeJit {
void setAccurateFloats(bool accurate) { requestedAccurate = accurate; }
} // namespace BytecodeJit

namespace BytecodeJitLir::SoftF64 {

bool accurate() { return forced ? forcedAccurate : (requestedAccurate || !fastUsable); }
void setFastUsable(bool usable) { fastUsable = usable; }
void forceMode(bool accurate, bool on) {
    forced = on;
    forcedAccurate = accurate;
}

static_assert(sizeof(Word) == 4, "the software double mode is only meant for 32-bit targets");

void LIR_FUNC addImpl(double *dst, const double *a, const double *b) { *dst = *a + *b; }
void LIR_FUNC subImpl(double *dst, const double *a, const double *b) { *dst = *a - *b; }
void LIR_FUNC mulImpl(double *dst, const double *a, const double *b) { *dst = *a * *b; }
void LIR_FUNC divImpl(double *dst, const double *a, const double *b) { *dst = *a / *b; }
void LIR_FUNC fromWordImpl(double *dst, Word value) { *dst = static_cast<double>(value); }
void LIR_FUNC fromS32Impl(double *dst, Word value) { *dst = static_cast<double>(static_cast<int32_t>(value)); }

Word LIR_FUNC toWordImpl(const double *value) {
    const double v = *value;
    if (v != v) return 0;
    if (v >= 2147483647.0) return INT32_MAX;
    if (v <= -2147483648.0) return INT32_MIN;
    return static_cast<Word>(static_cast<int32_t>(v));
}

namespace {

template <Cond C>
Word LIR_FUNC compareImpl(const double *a, const double *b) {
    const double x = *a, y = *b;
    if constexpr (C == ORDERED_EQUAL || C == F_EQUAL) return x == y;
    else if constexpr (C == ORDERED_NOT_EQUAL) return x < y || x > y;
    else if constexpr (C == ORDERED_LESS || C == F_LESS) return x < y;
    else if constexpr (C == ORDERED_GREATER || C == F_GREATER) return x > y;
    else if constexpr (C == ORDERED_LESS_EQUAL) return x <= y;
    else if constexpr (C == ORDERED_GREATER_EQUAL) return x >= y;
    else if constexpr (C == UNORDERED) return x != x || y != y;
    else if constexpr (C == UNORDERED_OR_NOT_EQUAL) return !(x == y);
    else return !(x < y);
}

using Fn = void *;
template <typename T>
Fn fn(T pointer) { return reinterpret_cast<Fn>(pointer); }

Word LIR_FUNC d_W_FFW(Word c, const double *a, const double *b, void *f) { return reinterpret_cast<Word(LIR_FUNC *)(double, double, Word)>(f)(*a, *b, c); }
void LIR_FUNC d_F_W(Word a, double *out, void *f) { *out = reinterpret_cast<double(LIR_FUNC *)(Word)>(f)(a); }
void LIR_FUNC d_F_F(const double *a, double *out, void *f) { *out = reinterpret_cast<double(LIR_FUNC *)(double)>(f)(*a); }
void LIR_FUNC d_V_PF(void *p, const double *a, void *f) { reinterpret_cast<void(LIR_FUNC *)(void *, double)>(f)(p, *a); }
void LIR_FUNC d_V_PFF(void *p, const double *a, const double *b, void *f) { reinterpret_cast<void(LIR_FUNC *)(void *, double, double)>(f)(p, *a, *b); }
void LIR_FUNC d_F_FF(const double *a, const double *b, double *out, void *f) { *out = reinterpret_cast<double(LIR_FUNC *)(double, double)>(f)(*a, *b); }
void LIR_FUNC d_F_PP(void *p, void *q, double *out, void *f) { *out = reinterpret_cast<double(LIR_FUNC *)(void *, void *)>(f)(p, q); }
void LIR_FUNC d_F_FW(Word w, const double *a, double *out, void *f) { *out = reinterpret_cast<double(LIR_FUNC *)(double, Word)>(f)(*a, w); }
void LIR_FUNC d_F_P(void *p, double *out, void *f) { *out = reinterpret_cast<double(LIR_FUNC *)(void *)>(f)(p); }
void LIR_FUNC d_V_PFW(void *p, Word w, const double *a, void *f) { reinterpret_cast<void(LIR_FUNC *)(void *, double, Word)>(f)(p, *a, w); }

struct Shape {
    Sig signature;
    Fn function;
};

const Shape shapes[] = {
    {LIR_ARGS3(W, F64, F64, W), fn(&d_W_FFW)},
    {LIR_ARGS1(F64, W), fn(&d_F_W)},
    {LIR_ARGS1(F64, F64), fn(&d_F_F)},
    {LIR_ARGS2V(P, F64), fn(&d_V_PF)},
    {LIR_ARGS3V(P, F64, F64), fn(&d_V_PFF)},
    {LIR_ARGS2(F64, F64, F64), fn(&d_F_FF)},
    {LIR_ARGS2(F64, P, P), fn(&d_F_PP)},
    {LIR_ARGS2(F64, F64, W), fn(&d_F_FW)},
    {LIR_ARGS1(F64, P), fn(&d_F_P)},
    {LIR_ARGS3V(P, F64, W), fn(&d_V_PFW)},
};

} // namespace

void add(double *dst, const double *a, const double *b) { addImpl(dst, a, b); }
void sub(double *dst, const double *a, const double *b) { subImpl(dst, a, b); }
void mul(double *dst, const double *a, const double *b) { mulImpl(dst, a, b); }
void div(double *dst, const double *a, const double *b) { divImpl(dst, a, b); }
void fromWord(double *dst, Word value) { fromWordImpl(dst, value); }
void fromS32(double *dst, Word value) { fromS32Impl(dst, value); }
Word toWord(const double *value) { return toWordImpl(value); }
Word toS32(const double *value) { return toWordImpl(value); }

Compare comparison(Cond condition) {
    switch (condition) {
    case ORDERED_EQUAL:
        return &compareImpl<ORDERED_EQUAL>;
    case ORDERED_NOT_EQUAL:
        return &compareImpl<ORDERED_NOT_EQUAL>;
    case ORDERED_LESS:
        return &compareImpl<ORDERED_LESS>;
    case ORDERED_GREATER:
        return &compareImpl<ORDERED_GREATER>;
    case ORDERED_LESS_EQUAL:
        return &compareImpl<ORDERED_LESS_EQUAL>;
    case ORDERED_GREATER_EQUAL:
        return &compareImpl<ORDERED_GREATER_EQUAL>;
    case UNORDERED:
        return &compareImpl<UNORDERED>;
    case UNORDERED_OR_NOT_EQUAL:
        return &compareImpl<UNORDERED_OR_NOT_EQUAL>;
    case UNORDERED_OR_GREATER_EQUAL:
        return &compareImpl<UNORDERED_OR_GREATER_EQUAL>;
    case F_EQUAL:
        return &compareImpl<F_EQUAL>;
    case F_LESS:
        return &compareImpl<F_LESS>;
    case F_GREATER:
        return &compareImpl<F_GREATER>;
    default:
        return nullptr;
    }
}

bool dispatcher(Sig signature, Dispatcher &out) {
    for (const Shape &shape : shapes) {
        if (shape.signature != signature) continue;
        out = Dispatcher();
        out.function = shape.function;
        out.returnsDouble = sigReturn(signature) == ArgType::F64;
        ArgType ints[4];
        int count = 0;
        for (int i = 0; i < 4 && sigArgument(signature, i) != ArgType::Void; i++) {
            if (sigArgument(signature, i) == ArgType::F64) out.doubles++;
            else ints[count++] = sigArgument(signature, i);
        }
        out.integers = count;
        ArgType ret = out.returnsDouble ? ArgType::Void : sigReturn(signature);
        ArgType args[4];
        int n = 0;
        for (int i = 0; i < count; i++)
            args[n++] = ints[i];
        for (int i = 0; i < out.doubles; i++)
            args[n++] = ArgType::P;
        if (out.returnsDouble) args[n++] = ArgType::P;
        args[n++] = ArgType::P;
        if (n > 4) return false;
        out.lowered = sig(ret, args[0], n > 1 ? args[1] : ArgType::Void, n > 2 ? args[2] : ArgType::Void, n > 3 ? args[3] : ArgType::Void);
        return true;
    }
    return false;
}

} // namespace BytecodeJitLir::SoftF64

#endif
